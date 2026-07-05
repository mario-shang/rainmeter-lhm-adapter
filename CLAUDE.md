# Rainmeter LHM Adapter

## 项目目标

做一个 Rainmeter 插件 DLL，伪装成 HWiNFO 插件接口，内部通过 LibreHardwareMonitor (LHM) 的 WMI 命名空间读取传感器数据。让现有所有 HWiNFO 皮肤零修改直接可用。

## 背景

- HWiNFO 7.0+ 将 Shared Memory 功能划入付费 Pro 许可证，大量 Rainmeter 用户失去免费数据源
- LibreHardwareMonitor (LHM) 是开源替代，通过 WMI 暴露传感器数据
- 现有 LHM Rainmeter 插件 (abichinger/Rainmeter-HardwareMonitor) 要求皮肤改用语义名称寻址，无法复用 HWiNFO 皮肤
- 本项目做适配层：接收 HWiNFO 的数字 ID，内部映射到 LHM 的 WMI 查询

## 技术方案

### 两边的接口差异

**HWiNFO 皮肤 Measure 段（现有皮肤）：**
```ini
[Measure]
Measure=Plugin
Plugin=HWiNFO.dll
HWiNFOSensorId=1234567890
HWiNFOSensorInstance=0
```

**LHM WMI 查询参数（abichinger 插件格式）：**
```ini
[Measure]
Measure=Plugin
Plugin=OpenHardwareMonitor.dll
Namespace=LibreHardwareMonitor
HardwareType=CPU
HardwareName=AMD Ryzen 5 3600
SensorType=Temperature
SensorName=CPU Package
```

### 适配方案

做一个新 DLL 命名为 `HWiNFO.dll`（或 `LHMAdapter.dll`），实现：
1. 接收与 HWiNFO 插件相同的参数（HWiNFOSensorId、HWiNFOSensorInstance）
2. 读取映射配置文件（INI），将数字 ID 翻译成 LHM 的 WMI 查询参数
3. 通过 WMI 查询 LHM 获取传感器值
4. 返回数值给 Rainmeter

### 映射配置文件格式

文件位置：`%APPDATA%/Rainmeter/Plugins/LHMAdapter/sensor_map.ini`

```ini
[Sensors]
; HWiNFOSensorId -> LHM WMI query parameters (pipe-separated)
; 格式: HardwareType|HardwareName|SensorType|SensorName
1234567890 = CPU||Temperature|CPU Package
0987654321 = GpuNvidia||Temperature|GPU Core
1357924680 = SuperIO|Nuvoton NCT6797D|Fan|Fan #1
```

### 传感器扫描工具

配套命令行工具 `generate_map.exe`：
1. 通过 WMI 枚举 LHM 所有传感器
2. 为每个传感器生成一个唯一数字 ID（哈希或递增）
3. 输出 sensor_map.ini
4. 用户确认后放到 Rainmeter 插件目录

### Rainmeter 插件 API

Rainmeter 插件是标准 C++ DLL，需导出以下函数：

```cpp
// 初始化插件
UINT Initialize(HMODULE instance, UINT id, const wchar_t* iniFile, const wchar_t* section, const wchar_t* measure);

// 更新传感器值（每次刷新调用）
double Update(UINT id);

// 重新加载配置
void Reload(UINT id, const wchar_t* iniFile, const wchar_t* section, const wchar_t* measure);

// 获取字符串值（可选，用于传感器名称等）
const wchar_t* GetString(UINT id, int flags);

// 释放资源
void Finalize(HMODULE instance, UINT id);
```

参考文档：
- https://docs.rainmeter.net/developers/plugin-api/
- https://github.com/rainmeter/rainmeter/tree/master/Plugins/PluginTemplate

### WMI 查询 LHM

LHM 通过 WMI 暴露传感器数据，命名空间为 `LibreHardwareMonitor`：

```csharp
// WMI 查询示例
ManagementObjectSearcher searcher = new ManagementObjectSearcher(
    @"\LibreHardwareMonitor",
    "SELECT * FROM Sensor"
);
foreach (var sensor in searcher.Get())
{
    string sensorType = sensor["SensorType"].ToString();   // Temperature, Load, Fan, etc.
    string sensorName = sensor["Name"].ToString();           // CPU Package, GPU Core, etc.
    float value = float.Parse(sensor["Value"].ToString());
    string parentType = sensor["ParentType"].ToString();    // CPU, GpuNvidia, etc.
}
```

参考：https://github.com/abichinger/Rainmeter-HardwareMonitor

## 项目结构

```
rainmeter-lhm-adapter/
├── CLAUDE.md                    ; 本文件，项目上下文
├── README.md                    ; 项目说明（面向用户）
├── .gitignore
├── Plugin/                      ; C++ DLL — Rainmeter 插件
│   ├── CMakeLists.txt
│   ├── src/
│   │   ├── Plugin.cpp           ; Rainmeter 插件接口实现
│   │   ├── LhmWmiClient.cpp     ; WMI 查询 LHM 传感器
│   │   ├── LhmWmiClient.h
│   │   ├── SensorMap.cpp        ; 读取映射配置 INI
│   │   └── SensorMap.h
│   └── tests/
│       └── test_sensor_map.cpp
├── Tools/
│   └── generate_map/            ; C# 传感器扫描工具
│       ├── Program.cs
│       └── generate_map.csproj
├── Skins/                       ; 适配示例皮肤
│   └── example/
│       └── example.ini
└── docs/
    └── architecture.md          ; 设计文档
```

## 开发优先级

### Phase 1: 核心插件 (MVP)
- [ ] 实现 Rainmeter 插件 API（Initialize/Update/Reload/Finalize）
- [ ] 实现 WMI 查询 LHM 传感器
- [ ] 实现映射配置 INI 读取
- [ ] 基本测试：一个传感器 ID 能读到正确值

### Phase 2: 扫描工具
- [ ] 枚举 LHM 所有传感器
- [ ] 生成 sensor_map.ini
- [ ] 输出友好的传感器列表供用户确认

### Phase 3: 皮肤适配验证
- [ ] 选一个流行的 HWiNFO 皮肤（如 Gadgets）
- [ ] 用扫描工具生成映射
- [ ] 验证皮肤能正确显示所有传感器值
- [ ] 整理安装文档

### Phase 4: 开源发布
- [ ] README 安装指南
- [ ] Release 打包（DLL + 扫描工具 + 示例皮肤）
- [ ] 提交到 Rainmeter 社区

## 技术约束

- 插件 DLL 用 C++ 开发（Rainmeter 插件标准）
- 扫描工具用 C# 开发（直接复用 LHM WMI 接口）
- 编译目标：x64（Rainmeter 4.x 默认 64 位）
- 不依赖 .NET Runtime（插件 DLL 本身应为原生 C++）
- WMI 调用使用 COM API（不依赖 .NET System.Management）
- 映射文件用 INI 格式（与 Rainmeter 配置风格一致）

## 已知风险

1. **WMI 性能**：WMI 查询比 HWiNFO 共享内存慢，可能影响高频刷新皮肤。缓解：插件内部缓存传感器值，按 Rainmeter Update 间隔刷新
2. **管理员权限**：LHM 需要管理员权限读取部分传感器，Rainmeter 也需要以管理员运行
3. **传感器 ID 不稳定**：LHM 重启后 WMI 实例路径可能变化。缓解：用 HardwareType+SensorName 做主键，不用 WMI 实例路径
4. **不同硬件传感器名称不同**：每台机器的 sensor_map.ini 不同，需要扫描工具生成
