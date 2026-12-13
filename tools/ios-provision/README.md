# C3 配网 iPhone 验收客户端

使用同一份 **GAgent Provision 1.0.0 (1)** 验收两种固件的 BLE 和 SoftAP。客户端只通过乐鑫 ESPProvision 进行 BLE 搜索、SoftAP 接入、Security 2 会话、提交和状态轮询。它校验板端元数据中的 Security 2、补丁版本 1，并显示状态响应里的板端 IPv4。UART 的 DHCP 记录应与该地址一致。

| 构建输入 | 版本和提交 |
| --- | --- |
| ESPProvision | [3.2.0 · 78e58f010f8539f800bce063a26d3e4c4ac596b9](https://github.com/espressif/esp-idf-provisioning-ios/releases/tag/3.2.0) |
| SwiftProtobuf | [1.22.0 · f25867a208f459d3c5a06935dceb9083b11cd539](https://github.com/apple/swift-protobuf/releases/tag/1.22.0) |

SwiftProtobuf 1.22.0 符合 ESPProvision 的 Podfile 约束。归档摘要见 [sources.sha256](sources.sha256)。准备阶段仅将 ESPProvision 的 SwiftPM 依赖指向本地 SwiftProtobuf，保留两份归档的源码和许可证。

## 准备和构建

在仓库根目录运行。第一条仅获取固定公开源归档。其后验证摘要、解包和编译均可离线执行。

```sh
sh tools/ios-provision/sources.sh fetch
sh tools/ios-provision/sources.sh prepare
xcodebuild -project tools/ios-provision/ProvisionClient.xcodeproj \
  -scheme ProvisionClient -destination 'generic/platform=iOS' \
  -derivedDataPath "$PWD/build/ios-provision/derived" -skipPackageUpdates \
  CODE_SIGNING_ALLOWED=NO COMPILER_INDEX_STORE_ENABLE=NO build
```

2026-12-07 用 Xcode 27.2（27B52）和 iPhoneOS SDK 27.2 离线构建通过。产物在 `build/ios-provision/derived/Build/Products/Debug-iphoneos/ProvisionClient.app`。本次 arm64 可执行文件的 SHA-256 为 `5644279b95938ebfd8e89d345119506613ac49da699c4260ea0828bc0f8dcafa`。设备安装和运行待开发签名与实体 iPhone 就绪后进行。

安装需要 iOS 15 或更新的实体 iPhone 和可签发带 Hotspot Configuration、Access Wi-Fi Information 权限的开发签名。用 Xcode 打开 [项目](ProvisionClient.xcodeproj/project.pbxproj)，在目标的 **Signing & Capabilities** 选择可用团队，再选择连接的 iPhone 运行。如果 Xcode 要求信任，解锁手机确认。首次开发安装按手机提示启用开发者模式并重启。 [Apple 真机运行说明](https://developer.apple.com/documentation/xcode/running-your-app-on-simulated-or-physical-devices) · [启用开发者模式](https://developer.apple.com/documentation/xcode/enabling-developer-mode-on-a-device)

无开发签名时可先用中国区 App Store 的乐鑫 **ESP BLE Provisioning** 3.3.0 做连通性验证。该应用可以在设置中切换 BLE／SoftAP 和 Security 2。商店只明确列出旧应用 3.2.0 使用 ESPProvision 3.2.0，且对应 SDK 标签的示例成功页只展示连接成功。正式证据使用显示板端 IPv4 的固定客户端。 [乐鑫 App Store 版本记录](https://apps.apple.com/cn/app/esp-ble-provisioning/id1473590141) · [乐鑫示例状态页](https://github.com/espressif/esp-idf-provisioning-ios/blob/78e58f010f8539f800bce063a26d3e4c4ac596b9/Example/ESPProvisionSample/ESPProvisionSample/Provision/StatusViewController.swift)

## iPhone 操作

1. 选中当前固件启用的入口，输入板端显示的设备名和测试用 Security 2 用户名、密码。BLE 需要允许蓝牙。SoftAP 需要允许本地网络，按系统弹窗加入热点。若系统未加入，可先在手机的 Wi-Fi 设置中手动加入，再切回客户端。受保护的设备热点需要在 SoftAP 密码栏提供该热点的密码。
2. 出现 Security 2 会话就绪提示后，输入独立 2.4 GHz WPA2 DHCP 热点的 SSID、密码。目标热点使用与配网 SoftAP 的 `192.168.4.0/24` 不同的网段。错误密码轮应使用格式有效的错误密码，等待板端返回失败。客户端通过原会话发送 `prov-ctrl` 重置请求，收到确认后在同一入口重新输入正确密码并提交。
3. 记录 `Device IPv4 confirmed` 的地址并与 UART 的 DHCP 地址比对。证据只截取结果区和版本行。独立复位轮在板端复位后选 **Start a new session** 重走流程。

客户端关闭 SDK 日志，直接在内存中传递目标凭据，提交后清空密码输入，成功或断开时清空 SSID。应用只对配网 SoftAP 使用 iOS 热点配置，目标热点信息经 Security 2 发送给开发板。Mac 可保留原 Wi-Fi 网络。
