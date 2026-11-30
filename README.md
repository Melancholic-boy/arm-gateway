# 网关 v2 实板演示

目标是短按实体 KEY0，看到 Windows 收到 RTU 请求，并在板端接收库查到这条样本。实验使用 i.MX6ULL ALPHA、出厂内核 `4.1.15-ge48931b1`、USB 转 RS232 和 Windows 软件从站。MQTT Broker 与接收端运行在板端回环地址。

## 1. 解包与准备 KEY0

在 Windows 解包一份，用于运行 `windows/rtu_rs232_slave.ps1`。把同一个 `gateway-v2-lab.tar.gz` 通过 SSH 或 TF 卡复制到开发板 `/home/root`，然后在板上解包并核对摘要。

```sh
cd /home/root
tar -xzf gateway-v2-lab.tar.gz
cd gateway-v2-lab
sha256sum -c SHA256SUMS
```

如果当前仍运行原厂 DTB，将 `key0/imx6ull-gateway-key-test.dtb` 复制到 `/run/media/mmcblk1p1/`，该目录是已验证板子的 eMMC 第 1 分区。保留原厂文件和原启动环境。从 USB 调试串口重启并中断自动启动，在 U-Boot 依次读取内核与测试 DTB。

```text
mmc dev 1
fatload mmc 1:1 0x80800000 zImage
fatload mmc 1:1 0x83000000 imx6ull-gateway-key-test.dtb
```

两个文件均加载成功后，用已验证板子的参数临时启动。

```text
setenv bootargs console=ttymxc0,115200 root=/dev/mmcblk1p2 rootwait rw
bootz 0x80800000 - 0x83000000
```

在 Linux 中加载模块并检查绑定。已加载时可直接查看绑定路径。

```sh
cd /home/root/gateway-v2-lab
test -d /proc/device-tree/gateway-sample-key &&
    /sbin/insmod ./key0/gateway_sample_key.ko
readlink /sys/bus/platform/devices/gateway-sample-key/driver
```

## 2. 启动采集并按一次键

在板端创建独立数据目录。此配置启动采一次，此后每 5 分钟采一次，并监听 `Gateway Sample Key`。

```sh
run=$(mktemp -d /home/root/gateway-v2-demo.XXXXXX)
cp config/gateway-key0-demo.json "$run/gateway.json"
./gateway_service "$run/gateway.json" --check
```

将 Windows USB 转 RS232 接到开发板 COM3（`/dev/ttymxc2`）。Windows 从解包目录运行脚本，将 `COM5` 换成实际端口。

```powershell
.\windows\rtu_rs232_slave.ps1 -Port COM5 -Count 2
```

在板端运行 `./gateway_service "$run/gateway.json"`。看到 `sample_key_ready` 和第一条 `sample_saved` 后，短按一次 KEY0。Windows 应收到第二帧并回复。板端用同一个 `request_id` 找到 `manual_requested`、`manual_dispatched`、`manual_sampled` 和 `sample_saved`，记下手动样本的 `record_id`。示例读数为 −12.3 ℃、60.4% RH。按 Ctrl+C 停止网关后运行 `./gateway_outbox "$run/source.db" 5`，应看到 `samples=2 pending=2`。

## 3. 补发和对账

在同一个板端终端执行下面这组命令。用测试 Broker 和接收进程处理刚才采集的两条记录。接收端参数 `1` 让它故意丢掉第一条业务 ACK，方便从日志观察重发。

```sh
(
    ./mosquitto -c config/mosquitto-local.conf > "$run/broker.log" 2>&1 &
    broker=$!
    ./gateway_receiver "$run/received.db" 18883 0 1 > "$run/receiver.log" 2>&1 &
    receiver=$!
    trap 'kill "$receiver" "$broker" 2>/dev/null; wait "$receiver" "$broker" 2>/dev/null' EXIT
    ./gateway_upload "$run/source.db" 18883 8 100
)
./gateway_outbox "$run/source.db" 5
sqlite3 "$run/received.db" 'SELECT gateway_id, record_id, payload FROM received ORDER BY record_id;'
```

预期源库为 `samples=2 pending=0`，接收库只有两个不同的 `record_id`，第二条就是刚才按键产生的样本。`receiver.log` 中出现 `ack_dropped` 和 `duplicate` 即可解释重发和去重。

## 4. 从源码构建

在 WSL 的项目目录编译并执行回归。

```sh
cmake -S . -B build/v2-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build/v2-native --parallel 2
ctest --test-dir build/v2-native --output-on-failure
```

交叉编译前，将 `GATEWAY_SDK_ROOT` 指向已安装的 Bootlin `armv7-eabihf` musl SDK。

```sh
bash scripts/build-arm-deps.sh
bash scripts/build-gateway-arm.sh
```

使用匹配板端内核配置和 `Module.symvers` 的厂商 Kbuild 目录编译 KEY0 模块，命令为 `bash scripts/build-key-module.sh KERNEL_BUILD_DIR CROSS_COMPILE_PREFIX`。测试 DTB 用 `bash scripts/build-key-dtb.sh FACTORY_DTB` 从原厂 DTB 生成。将已验收且与 `kernel/key0/SHA256SUMS` 匹配的两个产物放在 `artifacts/` 后，可用 `bash scripts/package-v2-lab.sh` 组装演示包。

`vendor/reactor` 复用早先的 `epoll-echo` 项目组件，模板提交为 `d242694282a782d767b09ea848ec486dd895de16`。源文件摘要保存在 `vendor/reactor/SHA256SUMS`。
