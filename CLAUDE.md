# Rainmeter LHM Adapter

## 项目目标

做一个 Rainmeter 插件 DLL，伪装成 HWiNFO 插件接口，内部通过原生宿主 .NET
Framework CLR、直接驱动 LibreHardwareMonitorLib.dll 读取传感器数据，让现有
HWiNFO 皮肤切换到 LHM（两条路线见下文「传感器寻址路线」）。

## 背景

- HWiNFO 7.0+ 将 Shared Memory 功能划入付费 Pro 许可证，大量 Rainmeter 用户失去免费数据源
- LibreHardwareMonitor (LHM) 是开源替代；其 WMI 命名空间在标准发行版中并不随附（Phase 1 的 WMI 路径本机不可用），因此改为直接加载 LibreHardwareMonitorLib.dll（LHM GUI 用的同一托管库）
- 现有 LHM Rainmeter 插件 (abichinger/Rainmeter-HardwareMonitor) 要求皮肤改用语义名称寻址，无法复用 HWiNFO 皮肤
- 本项目做适配层：接收 HWiNFO 的数字 ID，经 sensor_map.ini 映射到 LHM 传感器四元组，返回数值给 Rainmeter

## 传感器寻址路线（Phase 3B 决策）

分析后确定：传感器寻址有两条可行路线，插件最终**同时支持**；当前代码里的
合成 FNV 数字 ID 是过渡状态，将被替换。

### 路线 A — 兼容现存 HWiNFO 皮肤（真·HWiNFO ID 映射）

- 皮肤照旧写 `HWiNFOSensorId=<真·HWiNFO 传感器 ID>`，原样不动。
- `sensor_map.ini` 的 key 是**真·HWiNFO ID**（非 FNV 哈希），值是 LHM 四元组。
- 建表：跑一次导入器，HWiNFO（免费版即可）在场时读其共享内存/传感器表，按名字
  匹配到 LHM 传感器，生成「真 ID → LHM 四元组」表；建表后运行时不再需要 HWiNFO。
- 代价：需 HWiNFO 在场一次；优点：现存皮肤零改动。
- 约束：真·HWiNFO ID 逐机器不同，表必然逐机器；无「一表通吃所有机器」（与 HWiNFO
  自身逐机器 ID 模型一致；皮肤分享的是布局，ID 由用户各自填，是该生态常态）。

### 路线 B — LHM 原生别名（零 HWiNFO）

- 皮肤写 `LHMSensor=<HardwareType>|<HardwareName>|<SensorType>|<SensorName>`
  （四元组即人可读别名；`HardwareName` 留空=通配）。
- 插件直接拿四元组查 LHM，**无 sensor_map.ini、无数字 ID、无哈希**。
- 拷贝工具：把 `generate_map.exe` 改用途——列出每条传感器的可复制四元组（及 LHM
  的 `ISensor.Identifier` 稳定标识供高级用户选用）。
- 代价：现存 HWiNFO 皮肤需逐条把 `HWiNFOSensorId=` 改成 `LHMSensor=`（与 HWiNFO
  本身「逐个填 ID」同等摩擦）；优点：彻底不依赖 HWiNFO。

### 为什么合成 FNV ID 要换掉

当前 `sensor_map.ini` 的 key 是 LHM 四元组的 FNV-1a 哈希（合成 ID），它既不等于
真·HWiNFO ID（现存皮肤对不上、非即插即用），又把机器名哈希进去（不可跨机器），
两头不靠。路线 A 用真 ID、路线 B 用别名，都比它强，故合成 ID 仅作过渡保留。

## 技术方案

### 架构（Phase 2 起）

原生 C++ 插件 DLL（HWiNFO.dll）宿主 .NET Framework 4 CLR：CorBindToRuntimeEx
(mscoree.dll) 拿到 ICorRuntimeHost → 默认 AppDomain → CreateInstanceFrom 加载
托管桥 LhmBridge.dll，再用 System.Type.InvokeMember 反射调用桥的
Configure/Initialize/GetValue/ListSensors/Shutdown。LHM 的 Computer/Hardware/Sensor
遍历与匹配全在 LhmBridge（C#）里实现，原生侧只 marshal 字符串与 double。
无 WMI、无 pythonnet。

数据流：
  Rainmeter 皮肤 Measure=Plugin Plugin=HWiNFO.dll HWiNFOSensorId=<id>
    → Plugin.cpp 读 HWiNFOSensorId，SensorMap 查 sensor_map.ini 得四元组
      (HardwareType|HardwareName|SensorType|SensorName)
    → LhmLibClient → LhmBridge.GetValue(四元组) → LHM Computer/Sensor
    → 返回数值给 Rainmeter

### 两边的接口差异

HWiNFO 皮肤 Measure 段（现有皮肤）：
```ini
[Measure]
Measure=Plugin
Plugin=HWiNFO.dll
HWiNFOSensorId=1234567890
HWiNFOSensorInstance=0
```

内部映射（sensor_map.ini）：
```ini
[Sensors]
; HWiNFOSensorId = HardwareType|HardwareName|SensorType|SensorName
2568087404 = Cpu|Intel Core i5-7600|Load|CPU Total
1694799112 = Cpu|Intel Core i5-7600|Temperature|CPU Package
308864908  = GpuNvidia|NVIDIA GeForce RTX 3060|Temperature|GPU Core
```

### 映射配置文件格式

文件位置：`%APPDATA%\Rainmeter\Plugins\LHMAdapter\sensor_map.ini`
（皮肤 Measure 段可用 `LHMAdapterConfig=<绝对路径>` 覆盖，默认走上述路径）

ID 为对四元组 UTF-8 串 `HardwareType|HardwareName|SensorType|SensorName` 的 32 位
FNV-1a 哈希，与运行时句柄无关，重启稳定。

### 传感器扫描工具（Phase 3，方案 B）

`Tools/generate_map/generate_map.cpp` 编译为原生 `generate_map.exe`，复用
LhmLibClient（与插件同一条 CLR 宿主 + LhmBridge 枚举路径），调用
Bridge.ListSensors() 枚举全部传感器，对每个四元组算 FNV-1a 写入 sensor_map.ini。
扫描器与插件走同一枚举路径，ID 必然一致，且无 pythonnet 依赖。

### Rainmeter 插件 API

标准 C++ DLL，导出 Initialize/Update/Reload/GetString/Finalize（见
Plugin/src/RainmeterPluginApi.h、Plugin.cpp）。x64。

## 项目结构

```
rainmeter-lhm-adapter/
├── CLAUDE.md
├── README.md
├── docs/architecture.md          ; 设计文档
├── build.ps1                     ; 构建（CMake + csc）
├── install.ps1                    ; 装到 Rainmeter
├── Plugin/
│   ├── CMakeLists.txt
│   ├── LhmBridge/LhmBridge.cs    ; 托管桥（csc 编译为 LhmBridge.dll）
│   ├── src/
│   │   ├── Plugin.cpp            ; Rainmeter 插件接口
│   │   ├── LhmLibClient.cpp/.h   ; 原生 CLR 宿主，反射调用桥
│   │   ├── SensorMap.cpp/.h      ; 读 sensor_map.ini，ID→四元组
│   │   └── RainmeterPluginApi.h
│   └── tests/
│       ├── test_lhm_lib.cpp      ; LhmLibClient 端到端冒烟
│       ├── test_plugin.cpp       ; 加载 HWiNFO.dll 跑插件导出（ID→值）
│       └── test_sensor_map.cpp   ; SensorMap 单元测试
├── Tools/generate_map/
│   └── generate_map.cpp          ; 原生 sensor_map 生成器
└── Skins/example/example.ini     ; 示例皮肤（用真实 ID）
```

## 开发优先级

### Phase 1: 核心插件 (MVP) ✅
原生 C++ 插件接口 + SensorMap INI 读取（Phase 1 的 WMI 客户端已废弃）

### Phase 2: CLR 宿主直驱 LHM ✅
弃用 WMI，原生宿主 CLR + LhmBridge 反射调用 LibreHardwareMonitorLib，端到端
跑通（test_lhm_lib 验证 CPU Load/Memory 等真实值）

### Phase 3: 安装验证、皮肤适配与 WMI 清理 ✅（本阶段）
- LhmBridge 加 ListSensors()，原生 generate_map.exe 生成 sensor_map.ini（无 pythonnet）
- 删除旧 C# WMI 扫描器（Program.cs/generate_map.csproj）与 generate_map.py
- 真实 Rainmeter 安装 + example 皮肤对齐真实 ID 验证（CPU/GPU 温度与负载）
- 文档同步去 WMI

### Phase 3B: Rainmeter 崩溃修复 + 寻址路线重定向（进行中）
- 真机 Rainmeter 加载 example 皮肤即崩（APPCRASH 0xc0000005，NULL 写于
  kernel32!BaseDllReadWriteIniFile）：根因是 CLR/LHM 跑在 Rainmeter 的 STA 插件
  线程上（CoInitializeEx(MULTITHREADED) 返回 RPC_E_CHANGED_MODE）。修复：LhmLibClient
  把所有 CLR 宿主 + InvokeMember 派发到插件自有的 MTA 工作线程；LhmBridge 加托管兜底
  try/catch + AppDomain.UnhandledException；Plugin.cpp GetString 悬垂指针改稳定缓冲。
- 寻址路线重定向：按上文「两条路线」替换合成 FNV ID（路线 A 真 ID + 路线 B LHMSensor 别名）。

### Phase 3C: 进程外宿主 + VSB 注册表（完成）
- 将 CLR + LHM 从 Rainmeter 进程拆出为独立的 lhm_host.exe（提升态，后台常驻），
  通过共享内存（seqlock）发布完整传感器表；插件 DLL 变为纯 C++ 共享内存读取器，
  Rainmeter 不再加载 .NET（见 docs/oop-host-design.md）。
- lhm_host.exe 同步写入 HWiNFO VSB 注册表（HKCU\SOFTWARE\HWiNFO64\VSB），
  使 SilverAzide Gadgets 等基于 Measure=Registry 的皮肤无需插件调用即可读取 LHM 数据。
- 已知遗留：Gadgets 皮肤检查 HWiNFO64.exe 进程（需改为 lhm_host.exe）；
  apply_skin_configs.ps1 仅 remap 了 GPU1 未改 GPU0（见 oop-host-design.md）。
### Phase 4: 开源发布（待办）
README 安装指南、Release 打包、提交 Rainmeter 社区

## 技术约束

- 插件 DLL 为原生 C++（Rainmeter 直接 LoadLibrary 加载）
- 原生侧用 CorBindToRuntimeEx + #import mscoree.tlb/mscorlib.tlb 宿主 CLR（不依赖 mscoree.lib / metahost.h，也不使用 C++/CLI）
- 桥接用 C#（LhmBridge.dll，csc 编译），反射调用，跨边界只 marshal 字符串/double
- 调桥接前必须先 Configure(LHM dll 路径) 再 Initialize()（JIT 顺序，见 architecture.md）
- 编译目标：x64（Rainmeter 4.x 默认 64 位）
- 映射文件用 INI 格式
- 扫描器原生，与插件同枚举路径（无 WMI、无 pythonnet）

## 已知风险

1. 管理员权限：宿主 CLR 与读 CPU 负载/内存/GPU(NVAPI) 不需管理员；CPU 核心温度/时钟走 LHM 内核驱动，需 Rainmeter 以管理员运行（见 architecture.md）
2. 传感器 ID 稳定：ID 为四元组 FNV-1a，与 LHM 运行时句柄无关，重启稳定；但换硬件/换机型后四元组变，需重新 generate_map
3. 不同硬件传感器名称不同：每台机器 sensor_map.ini 不同，需扫描工具生成
4. 流行皮肤（如 Gadgets）用 Settings 抽象层 + 多数据源、且依赖 HWiNFO 传感器枚举协议；本适配器通过 lhm_host.exe 写入 VSB 注册表（HKCU\SOFTWARE\HWiNFO64\VSB）使 Gadgets 皮肤的 Measure=Registry 路径可用；但皮肤仍检查 HWiNFO64.exe 进程，需改为 lhm_host.exe（见 oop-host-design.md「Gadgets skin integration」节）