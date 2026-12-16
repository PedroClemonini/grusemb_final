#ifndef BLE_STATUS_H
#define BLE_STATUS_H

#define BLE_DEVICE_NAME           "Lavadora-ESP32"
#define BLE_STATUS_PROTO_VERSION  1
#define BLE_STATUS_PACKET_LEN     18   // cabe nos 20 bytes de um notify com o MTU padrao

#define BLE_FLAG_DOOR_LOCKED  (1u << 0)
#define BLE_FLAG_RELAY_ON     (1u << 1)
#define BLE_FLAG_SENSORS_OK   (1u << 2)

void ble_status_init(void);

void ble_status_start(void);

#endif
