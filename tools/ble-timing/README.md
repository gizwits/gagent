# macOS BLE 首次发现测量

从仓库根目录构建，整个测量期间复用同一份签名应用。首次启动时在 macOS 的蓝牙权限提示中授权。

```sh
app="$PWD/build/ble-timing/GAgent BLE Timing.app"
sh tools/ble-timing/build.sh "$app"
open -n --stdout "$PWD/build/ble-timing/authorize.log" "$app" --args authorize
```

烧录后先独立验证扫描。测量运行期间需独占串口，CSV 须为新的绝对路径。

```sh
open -n --stdout "$PWD/build/ble-timing/scan.log" "$app" --args scan-only GAgents-C3
open -n --stdout "$PWD/build/ble-timing/measure.log" "$app" --args \
  measure GAgents-C3 /dev/cu.usbserial-110 "$PWD/build/ble-timing/c3-kernel.csv" 20 5000
```

C2 将广播名换成 `GAgents-C2`。工具保持重复扫描，以 `180D`、当前报告里的完整广播名和可连接标志筛选。首次扫描锁定此轮的外设标识；每次复位将 EN 拉低 500 ms，释放前 250 ms 要求接收端没有相同报告。起点为宿主用串口控制线请求释放 EN，终点为 macOS 分发的首条匹配广播回调。同一个单调时钟记录复位请求、释放请求、释放 ioctl 返回和回调。CSV 保留未收到广播的 `timeout` 样本。

结果包含扫描间隔以及蓝牙控制器、macOS 回调的延迟。对照时固定接收电脑和板位置、天线及扫描设置。
