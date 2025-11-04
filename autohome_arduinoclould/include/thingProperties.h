#pragma once
#include <ArduinoIoTCloud.h>
#include <Arduino_ConnectionHandler.h>

// SSID/PASS được WiFiManager cung cấp bên main.cpp
extern char SSID[];
extern char PASS[];

// Device credentials được định nghĩa tại main.cpp
extern const char DEVICE_LOGIN_NAME[];
extern const char DEVICE_KEY[];

// Khai báo callback khi giá trị cloud thay đổi
void onBedroomChange();
void onKitchenChange();
void onLivingRoomChange();
void onFanChange();

// Phân loại thiết bị để tích hợp Google Home đúng kiểu
//  - Đèn: CloudLight
//  - Quạt/công tắc: CloudSwitch
CloudLight bedroom;
CloudLight kitchen;
CloudLight livingRoom;
CloudSwitch fan;

// Đăng ký thuộc tính Cloud (cú pháp mới, không deprecated)
inline void initProperties() {
  ArduinoCloud.setBoardId(DEVICE_LOGIN_NAME);
  ArduinoCloud.setSecretDeviceKey(DEVICE_KEY);

  ArduinoCloud.addProperty(bedroom,    Permission::ReadWrite).onUpdate(onBedroomChange);
  ArduinoCloud.addProperty(kitchen,    Permission::ReadWrite).onUpdate(onKitchenChange);
  ArduinoCloud.addProperty(livingRoom, Permission::ReadWrite).onUpdate(onLivingRoomChange);
  ArduinoCloud.addProperty(fan,        Permission::ReadWrite).onUpdate(onFanChange);
}

// KHÔNG tạo WiFiConnectionHandler ở đây.
// Tạo ở main.cpp sau khi đã có SSID/PASS từ WiFiManager:
//   WiFiConnectionHandler ArduinoIoTPreferredConnection(SSID, PASS);
//   ArduinoCloud.begin(ArduinoIoTPreferredConnection);
