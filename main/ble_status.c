#include "ble_status.h"

#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "app_types.h"
#include "logger.h"

#define BLE_PERIOD_MS     250   // de quanto em quanto tempo a ble_task olha o status
#define BLE_HEARTBEAT_MS 2000   // sem mudancas, envia mesmo assim (o painel espera um pacote a cada 3 s)
#define BLE_POT_STEP       40   // quanto a leitura do POT precisa mudar para valer um envio (ignora o ruido)
#define PACKET_POT_OFFSET  16   // onde comeca a leitura do POT no pacote; antes dela vem todo o resto

#define WASHER_UUID128_INIT(id) BLE_UUID128_INIT( \
    0x10, 0x8b, 0x0e, 0x5d, 0x1c, 0x3a, 0x21, 0x9f, \
    0x8e, 0x4b, 0x3c, 0x7d, (id), 0x00, 0x5a, 0x6e)

static const ble_uuid128_t k_service_uuid = WASHER_UUID128_INIT(0x01);
static const ble_uuid128_t k_status_uuid  = WASHER_UUID128_INIT(0x02);

static const char *TAG = "BLE";

static uint16_t s_status_handle;      // "endereco" da caracteristica, preenchido pela NimBLE ao registrar
static uint8_t s_own_address_type;  // tipo de endereco BLE que a placa usa (publico / aleatorio)
static volatile bool s_synced;        // host pronto: ja pode anunciar e notificar

static uint8_t s_last_packet[BLE_STATUS_PACKET_LEN];
static portMUX_TYPE s_packet_mux = portMUX_INITIALIZER_UNLOCKED;

static int gap_event(struct ble_gap_event *event, void *arg);

static void write_u16_le(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)(value & 0xff);
    destination[1] = (uint8_t)(value >> 8);
}

static uint16_t clamp_u16(uint32_t value)
{
    return value > UINT16_MAX ? UINT16_MAX : (uint16_t)value;
}

static int16_t to_tenths(float value)
{
    return (int16_t)(value * 10.0f + (value >= 0 ? 0.5f : -0.5f));
}

static void build_packet(const machine_status_t *status, uint8_t packet[BLE_STATUS_PACKET_LEN])
{
    // Os 3 sim / nao viram bits de um byte so
    uint8_t flags = 0;
    if (status->door_locked) flags |= BLE_FLAG_DOOR_LOCKED;
    if (status->relay_on)    flags |= BLE_FLAG_RELAY_ON;
    if (status->sensors_ok)  flags |= BLE_FLAG_SENSORS_OK;

    packet[0] = BLE_STATUS_PROTO_VERSION;
    packet[1] = (uint8_t)status->state;
    packet[2] = (uint8_t)status->resume_state;
    packet[3] = (uint8_t)status->program;
    packet[4] = (uint8_t)status->error;
    packet[5] = flags;
    packet[6] = status->motor_duty_pct;
    packet[7] = (uint8_t)status->pot_type;
    write_u16_le(&packet[8],  clamp_u16(status->phase_remaining_s));
    write_u16_le(&packet[10], clamp_u16(status->total_remaining_s));
    write_u16_le(&packet[12], (uint16_t)to_tenths(status->temperature_c));
    write_u16_le(&packet[14], (uint16_t)to_tenths(status->humidity_pct));
    write_u16_le(&packet[16], status->pot_raw);
}

static int status_access(uint16_t conn_handle, uint16_t attr_handle,
                         struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    // Copia rapido sob a trava e so depois entrega a NimBLE (que pode demorar mais)
    uint8_t packet_copy[BLE_STATUS_PACKET_LEN];
    taskENTER_CRITICAL(&s_packet_mux);
    memcpy(packet_copy, s_last_packet, sizeof(packet_copy));
    taskEXIT_CRITICAL(&s_packet_mux);

    return os_mbuf_append(ctxt->om, packet_copy, sizeof(packet_copy)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def k_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &k_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &k_status_uuid.u,
                .access_cb = status_access,
                .val_handle = &s_status_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 },   // fim das caracteristicas
        },
    },
    { 0 },           // fim dos servicos
};

static void advertise(void)
{
    // Anuncio: flags + nome. O UUID de 128 bits nao cabe junto nos 31 bytes.
    struct ble_hs_adv_fields adv = { 0 };
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.name = (const uint8_t *)BLE_DEVICE_NAME;
    adv.name_len = strlen(BLE_DEVICE_NAME);
    adv.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&adv);
    if (rc != 0) {
        APP_LOGE(TAG, "Falha nos dados do anuncio (rc=%d)", rc);
        return;
    }

    // Resposta ao scan: UUID do servico, para o app filtrar so a lavadora
    struct ble_hs_adv_fields rsp = { 0 };
    rsp.uuids128 = &k_service_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        APP_LOGE(TAG, "Falha na resposta de scan (rc=%d)", rc);
        return;
    }

    struct ble_gap_adv_params params = { 0 };
    params.conn_mode = BLE_GAP_CONN_MODE_UND;   // qualquer um pode conectar
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;   // sempre visivel

    rc = ble_gap_adv_start(s_own_address_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc != 0) {
        APP_LOGE(TAG, "Falha ao anunciar (rc=%d)", rc);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            APP_LOGI(TAG, "Conectado (conn=%d)", event->connect.conn_handle);
        } else {
            APP_LOGW(TAG, "Conexao falhou (status=%d)", event->connect.status);
            advertise();
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        APP_LOGI(TAG, "Desconectado (motivo=0x%x)", event->disconnect.reason);
        advertise();   // volta a ficar visivel
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_status_handle) {
            APP_LOGI(TAG, "Notify do status %s", event->subscribe.cur_notify ? "ligado" : "desligado");
            if (event->subscribe.cur_notify) {
                // Manda o estado atual ja, sem esperar a proxima mudanca
                ble_gatts_notify(event->subscribe.conn_handle, s_status_handle);
            }
        }
        break;

    case BLE_GAP_EVENT_MTU:
        APP_LOGI(TAG, "MTU = %d", event->mtu.value);
        break;

    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    int rc = ble_hs_id_infer_auto(0, &s_own_address_type);
    if (rc != 0) {
        APP_LOGE(TAG, "Sem endereco BLE (rc=%d)", rc);
        return;
    }
    s_synced = true;
    APP_LOGI(TAG, "Anunciando como \"%s\"", BLE_DEVICE_NAME);
    advertise();
}

static void on_reset(int reason)
{
    s_synced = false;
    APP_LOGE(TAG, "Pilha BLE reiniciada (motivo=%d)", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();            // so retorna se alguem chamar nimble_port_stop()
    nimble_port_freertos_deinit();
}

// Decide se o pacote novo merece uma notificacao, comparando com o ultimo enviado
static bool should_notify(const uint8_t *new_packet, const uint8_t *sent_packet, TickType_t ticks_since_sent)
{
    // Qualquer campo, menos a leitura bruta do POT, que oscila o tempo todo
    if (memcmp(new_packet, sent_packet, PACKET_POT_OFFSET) != 0) {
        return true;
    }
    int new_pot = new_packet[PACKET_POT_OFFSET] | (new_packet[PACKET_POT_OFFSET + 1] << 8);
    int sent_pot = sent_packet[PACKET_POT_OFFSET] | (sent_packet[PACKET_POT_OFFSET + 1] << 8);
    if (abs(new_pot - sent_pot) >= BLE_POT_STEP) {
        return true;
    }
    return ticks_since_sent >= pdMS_TO_TICKS(BLE_HEARTBEAT_MS);
}

static void ble_task(void *arg)
{
    uint8_t sent_packet[BLE_STATUS_PACKET_LEN] = { 0 };   // ultimo pacote notificado
    TickType_t last_sent_tick = 0;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        machine_status_t status;
        if (app_status_get(&status)) {
            uint8_t new_packet[BLE_STATUS_PACKET_LEN];
            build_packet(&status, new_packet);

            // Sempre atualiza: quem ler a caracteristica recebe o valor mais recente
            taskENTER_CRITICAL(&s_packet_mux);
            memcpy(s_last_packet, new_packet, sizeof(new_packet));
            taskEXIT_CRITICAL(&s_packet_mux);

            // Notifica todos que assinaram; sem ninguem conectado nao faz nada
            TickType_t now = xTaskGetTickCount();
            if (s_synced && should_notify(new_packet, sent_packet, now - last_sent_tick)) {
                ble_gatts_chr_updated(s_status_handle);
                memcpy(sent_packet, new_packet, sizeof(sent_packet));
                last_sent_tick = now;
            }
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(BLE_PERIOD_MS));
    }
}

void ble_status_init(void)
{
    ESP_ERROR_CHECK(nimble_port_init());

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(k_services) == 0 ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(ble_gatts_add_svcs(k_services) == 0 ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(ble_svc_gap_device_name_set(BLE_DEVICE_NAME) == 0 ? ESP_OK : ESP_FAIL);
}

void ble_status_start(void)
{
    nimble_port_freertos_init(host_task);
    app_task_create(ble_task, "ble", TASK_BLE_STACK, TASK_BLE_PRIO, CORE_IO);
}
