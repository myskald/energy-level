# energy-level · 接收器协议与实测记录

在 Windows 11 x64 上关闭厂商面板后，两个 2.4 GHz 接收器都通过 Windows 自带的 HID 接口返回了数据。两者的 Windows 设备容器都显示已连接，但 `System.Devices.BatteryLife`、`BatteryPlusCharging` 和 `ChargingState` 都为空。程序分别查询两个型号，再统一显示结果。[Windows 电量属性说明](https://learn.microsoft.com/en-us/windows/win32/properties/props-system-devices-batterylife)

## 实机结果

| 设备 | 实测样本 | 结果 |
| --- | --- | --- |
| 迈从 MCHOSE G9 Pro | **20%**，电池供电 | 耳机直接上报，多次查询结果一致。还不知道百分比每次跳几格。 |
| Finalmouse UltralightX | **约 60%**，在线，未充电 | 3.996 V 经 XPanel 曲线换算。设备会在休眠或断开后留下旧电压。 |

鼠标在用户点击前后分别报告了链路断开和在线。断开时仍能读到 4.020 V，应丢弃。点击后读到 4.028 V，随后读到 4.012 V、3.996 V，分别约为 63%、61%、60%。短时间差值不足以判断耗电速度。另一次只监听厂商状态的 130 秒测试中，接收器主动发出了链路断开事件。

用一次汇总查询计时，约 9 ms 收齐鼠标的三个状态字段。耳机一次查询约 32 ms 收到回复。这两次测量从发送请求开始，不含启动、枚举、打开设备或渲染时间。尚未测量常驻内存、CPU 或对外设续航的影响。

## 怎样复测

在仓库根目录打开 PowerShell，移动鼠标后运行以下命令。也可以在鼠标静置后重跑，观察离线处理。

```powershell
python -B -X utf8 .\research\probe.py
```

[一次性脚本](./probe.py)只用本机 Python 标准库，查完就退出。它先核对产品名、USB 编号、设备修订号和 HID 集合，仅向匹配的两个厂商接口发送状态查询。没有键盘逻辑，不读取鼠标移动、按键或音频，不联网，不改配置。更换接收器或升级固件后，如果版本不匹配，脚本会跳过该设备。

## 查询协议与可信度

两者都使用 64 字节输入和输出报告。下表包含报告 ID，省略了请求尾部补零。接收时只解析对应的报告，超时、设备忙或收到异常内容时不显示 0%。

| 目标 | USB VID:PID · 修订号 | HID 用途页和用途 | 请求 | 有效回复示例 |
| --- | --- | --- | --- | --- |
| G9 Pro 电量 | `291D:385D · 0007` | `FF90:0001` | `55 65 01` | `55 65 14 02`，其中 `14` 为十六进制的 20 |
| ULX 无线链路 | `361D:0100 · 0303` | `FF00:0001` | `04 02 A4 00` | `05 03 24 01 01`，末字节 1 表示在线 |
| ULX 电压 | 同上 | 同上 | `04 02 85 00` | `05 04 05 02 BC 0F`，小端数值 4028 mV |
| ULX 充电状态 | 同上 | 同上 | `04 02 A5 00` | `05 03 25 01 00`，末字节 0 表示未充电 |

**耳机。** 本机另经版本查询确认接收器固件为 `0007`。同一 USB 编号有多个型号共用，应核对完整产品名。只实测了电池供电状态 `02`。充电、充满、关机时的行为还需要实机对照，暂时隐藏这些状态下的百分比。[G9 Pro 型号和版本判断](https://github.com/wushuai0802/myfinder-device-battery/blob/main/engine/providers/mchose_headset.py)与[迈从耳机协议记录](https://github.com/aipno/mchose-linux/blob/main/docs/HEADSET.md)可用于交叉核对。

**鼠标。** 已核对 [Finalmouse XPanel](https://xpanel.finalmouse.com/) 和 [OpenMouse 的电压换算](https://github.com/OpenMouse-Project/mouse-protocol/blob/da38edb512abda0cabde626f6f60c0aab914e8ae/src/finalmouse/index.ts#L657-L673)。例如 3880 至 4170 mV 对应 50% 至 75%，区间内线性插值。单独请求剩余百分比未获得有效回复。汇总查询可能带回旧电压，复测脚本只使用上表的分项请求，先查链路，断开就停止。[同型号的状态报告解析](https://github.com/ferloom/Wireless-Device-Battery-Monitor/blob/ed292953dd4254bf6f9b9908586c2084516f6d41/src/drivers/finalmouse.rs)

## 程序如何处理这些读数

- **满电附近。** 在线、未充电时曾收到 `05 04 05 02 24 11`，即 4388 mV。4380 mV 是曲线的满电点，程序将 4380 至 4500 mV 显示为 100%。超出 3000 至 4500 mV 的读数会被过滤。
- **休眠。** 接收器报告断开时，程序不采信新收到的电压。界面沿用本次运行中最近的有效电量。该数值参与[托盘图标](https://learn.microsoft.com/en-us/windows/win32/api/shellapi/nf-shellapi-shell_notifyiconw)的最低电量计算。首次启动时如果鼠标已休眠，须等首次唤醒后才有读数。
- **单进程，原生 Win32。** 通过系统 HID 接口共享访问，只打开目标厂商集合。利用[设备变更通知](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_register_notification)处理接收器插拔，利用[异步读取](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports)等待鼠标状态。界面只在数值或状态改变时重绘。
- **刷新。** 默认每 5 分钟查询一次，鼠标还会主动上报状态。启动、恢复、重连或打开面板时补查过期数据。电脑休眠前暂停请求。

支持的设备、使用方法和测试范围见[项目首页](../README.md)。
