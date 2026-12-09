[README.md](https://github.com/user-attachments/files/36095617/README.md)
# OTAE — ROB RUN External ESP (Research Archive)

> **归档说明**：这是一次针对 Unity IL2CPP + EAC/EOS 游戏的外部 ESP 研究与实现记录。
> 项目已停止开发，代码公开仅用于**反作弊研究与教育目的**。
> 账号已被封禁、架构已被检测，本文档记录的是"为什么失败"，比"怎么实现"更有价值。

---

## 目录结构

```
kernel/
  smxring/      内核读写驱动（IOCTL 接口，随机设备名，无符号链接）
  rsfilter/     伪装驱动（HWID spoofer 的签名内核组件）
client/         外部 ESP 客户端（C，WebView2 D3D11 叠加层）
loader/         NL 风格启动器（C++20 / ImGui / D3D11）
deploy/         开机引导、无窗口启动器、状态监控脚本
docs/           技术文档
```

---

## 技术要点

### 内核读写驱动 (smxring)

- 私有设备名，每次启动随机生成：`\Device\Smx<10位hex>`
- **不创建符号链接**（`\GLOBAL??` 目录干净）
- 客户端通过 `\\?\GLOBALROOT\Device\<name>` 访问
- IOCTL 基数自定义（`0x5E`），会话密钥校验
- 支持批量读取（一次 IOCTL 读多个地址）

### 外部 ESP 客户端

- 不持有游戏进程句柄（所有读取走 PID + IOCTL）
- WebView2 + DirectComposition 渲染叠加层
- 窗口类名/标题每次启动随机
- 通过 Unity IL2CPP 偏移解析世界实体列表、相机、骨骼

### 启动器

- NL 风格 UI（ImGui），一键部署 + 重启
- 部署内容：驱动、客户端、开机任务、一次性伪装任务
- HWID 伪装开关（注册表驱动）

### HWID 伪装

- **内存向量**（重启自动还原）：磁盘序列号、SMBIOS UUID、主板/系统序列号、显示器 EDID
- **持久化向量**（需手动还原）：MachineGuid
- 每次生成全新随机值，用完自动还原原始值
- 故意不碰：网卡 MAC（会导致网络栈初始化失败）、GPU 型号（会黑屏且型号不符）

---

## 失败复盘（重要）

### 检测结果

| 会话 | 存活时间 | 账号结局 |
|---|---|---|
| 第 1 次 | ~22 分钟 | 永久封禁 1824 天 |
| 第 2 次 | ~20 分钟 | 永久封禁 1824 天 |

封禁理由：`Security Violation`（作弊检测，**不是** HWID 封禁）。

### 已验证无效的改进

| 改进 | 结果 |
|---|---|
| 窗口类名/标题随机化 | 仍是 ~20 分钟被封 |
| 设备名随机 + 无符号链接 | 无效 |
| 驱动从 PsLoadedModuleList 摘链 | 无效，且触发 PatchGuard 蓝屏 |
| 客户端不持有游戏句柄 | 无效 |
| HWID 全向量伪装 | 只防硬件封，不防行为检测 |

### 结论

**"外部进程 + 内核驱动读内存"这套架构已被 EAC 可靠检测。**

检测点不在"特征"（名字/符号链接/模块列表），而在**行为**：
- 有未知设备对象在响应 IOCTL 探测
- 有额外 DComp 图层覆盖在游戏上
- 驱动代码页存在于内存但不在模块列表（反而更可疑）

### 附带发现：PatchGuard 陷阱

从 `PsLoadedModuleList` 摘链、修改 `DriverObject->DriverSection`
会触发 **0x109 CRITICAL_STRUCTURE_CORRUPTION**。

PatchGuard 每 10-60 分钟随机抽查一次，所以表现为"随机蓝屏"，
非常容易误判为硬件故障。想要稳定就不能摘链。

---

## 怎样才能不被检测

唯一可行方向：**Hypervisor（Type-1，运行在 OS 之下）**

- 用 NPT/EPT 直接读取物理内存 → 不产生任何进程句柄或设备访问
- 用 CPUID 指令陷阱传递数据 → 没有设备对象、没有 IOCTL
- 反作弊的检测面（句柄枚举、设备枚举、模块枚举）全部失效

难点：
- AMD SVM 的 VMCB 状态初始化极其挑剔（本项目卡在 VMRUN 崩溃）
- Windows 的栈检查（`RtlpGetStackLimits`）和异常回溯（`RtlpxVirtualUnwind`）
  会拒绝运行在非线程栈上的代码 → 不能随便切换 RSP
- 没有内核调试器（WinDbg + VM）几乎无法推进

---

## 法律与伦理

本项目代码仅作为**反作弊对抗研究**的公开记录。作者不鼓励、不支持
在任何在线游戏中使用作弊程序。使用外挂违反绝大多数游戏的用户协议，
可能导致账号与硬件封禁。

代码以 MIT 协议公开，仅供学习参考。

---

## License

MIT
