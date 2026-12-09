# STM32循迹避障小车

2026-12-09项目快照。包含V2.3 PA12原交接包、DAPLink诊断与烧录工具、单轮持续测试程序，以及PWM修正版。

**目录与版本**

| 目录 | 内容与用途 |
|---|---|
| [V2.3原交接包](V2.3_小车交接包_PA12_2026-12-09/00_先看这里.md) | 原版完整源码、Keil工程、PA12固件、接线与标定说明、硬件和赛道资料、配套工具及历史备份。 |
| [DAPLink_PA12](DAPLink_PA12/使用说明.txt) | 连接检查、原版烧录、只读读取模式7故障文本的入口。 |
| [LeftWheel_B_Continuous](LeftWheel_B_Continuous/使用说明.txt) | 单轮诊断：当前物理左轮接B口，上电倒计时3秒后以35% PWM持续转动，A口关闭；按底板红键停转。 |
| [PWM_Fix_PA12](PWM_Fix_PA12/使用说明.txt) | 修复运行期间反复触发TIM4 UG导致PWM计数器重启的问题；附完整源码、GNU构建入口、补丁、回归测试与镜像校验记录。 |

**硬件**

- STM32F103C8T6核心板、STM32_10B扩展底板。
- D157B双路驱动板、两台MG310霍尔编码电机。
- 感为V3.6八路灰度、前向HC-SR04超声波、左右WAVGAT VL53L4CD激光测距。
- 原版逻辑接线为A路左轮、B路右轮；单轮持续测试固件明确按物理左轮接B口编写。接线时以对应版本说明为准。

[逐线接线表](V2.3_小车交接包_PA12_2026-12-09/02_接线与标定/逐线接线表_PA12.md) · [烧录与实车标定](V2.3_小车交接包_PA12_2026-12-09/02_接线与标定/烧录与实车标定.md)

**固件与入口**

| 版本 | HEX | DAPLink烧录入口 |
|---|---|---|
| 原版完整循迹避障程序 | [Car_V23_Race_PA12.hex](DAPLink_PA12/Car_V23_Race_PA12.hex) | [02_flash_PA12.cmd](DAPLink_PA12/02_flash_PA12.cmd) |
| 单轮B路持续测试 | [LeftWheel_B_Continuous.hex](LeftWheel_B_Continuous/LeftWheel_B_Continuous.hex) | [01_flash_left_B.cmd](LeftWheel_B_Continuous/01_flash_left_B.cmd) |
| PWM修正版完整程序 | [Car_V23_PA12_PWMFix.hex](PWM_Fix_PA12/Car_V23_PA12_PWMFix.hex) | [01_flash_PWMFix.cmd](PWM_Fix_PA12/01_flash_PWMFix.cmd) |

单轮测试结束后，可通过[恢复原版入口](LeftWheel_B_Continuous/02_restore_PA12.cmd)恢复完整程序。烧录前按各目录说明断开电机，试转时架空驱动轮。

脚本复用本机RT-Thread Studio自带的PyOCD与GNU Arm工具链，默认安装位置为`D:\RT-ThreadStudio`。其他电脑需调整脚本中的SDK路径，或向`build.ps1`传入实际`CompilerBin`路径；无需把小车工程导入无关的RT-Thread项目。

**当前验证与标定状态**

- 原版固件已有烧录与16 KiB回读逐字节校验记录，见[原版回读验证](evidence/PA12_flash_readback.verification.json)。
- 单轮持续测试已生成HEX/BIN/ELF与[镜像校验记录](LeftWheel_B_Continuous/verification.json)。
- PWM修正版附有[构建及回归验证记录](PWM_Fix_PA12/validation.log)与[源文件及固件哈希](PWM_Fix_PA12/build-manifest.json)。这些记录不代表完整赛道实车验收已完成。
- 模式7先检查标定，再检查传感器。`LCPR`、`RCPR`、`LTURN`、`RTURN`默认均为0；用户当前尚未完成这四项实车标定，需按标定指南实测、录入并`SAVE`后继续联调。
- 灰度黑白校准、编码器方向与周长、测距有效性、绕障回线、终点窗口和整车赛道效果仍需逐项实车确认。

菜单短按切换1至7，长按约1.2秒后松手，模式2至7准备闪烁3秒后启动。8表示结束或按键停止，9表示故障停车；串口在返回菜单后可发送`LAST`查看上次原因。串口参数为115200、8N1。

**备份与校验**

[SNAPSHOT_SHA256.json](SNAPSHOT_SHA256.json)记录从当前工作目录复制的项目文件大小与SHA-256。仓库按原始字节保存文件，保留现有固件和源码哈希的一致性。`build/`、`logs/`、编译中间文件、运行时内存转储和本机界面设置通过`.gitignore`管理；已选取的构建与验证记录随项目保存。

原有ST及其他第三方文件保留各自版权说明和许可证，例如[VL53L4CD驱动许可证](PWM_Fix_PA12/Source/ToF/LICENSE.md)。
