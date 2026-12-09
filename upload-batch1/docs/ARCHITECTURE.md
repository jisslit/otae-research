# 架构说明

## 数据流

```
游戏进程 (ROB RUN)
   ↑ 只读，无句柄
   │
smxring.sys  (内核)  ← IOCTL 批量读
   ↑ \?\GLOBALROOT\Device\Smx<random>
   │
RobRunPort.exe (外部客户端)
   ├─ Unity IL2CPP 偏移解析
   ├─ 世界实体 → 相机 → 骨骼
   └─ D3D11 + DirectComposition 叠加渲染
```

## 关键偏移（构建 2026-12-05）

```c
#define SF_WORLD_ENTITIES   0x8247188
#define SF_CAMERA           0x8258130
#define SF_CHARACTER        0x825BEF0
#define SF_GAME_MODELS      0x81D5768
#define SF_WEAPONS          0x823D250
```

## 驱动加载链

```
Otae520Driver (SYSTEM, At startup)
  └─ otaeboot.exe
       ├─ 复制驱动到 D:\ProgramData\Microsoft\Caches\mscache####.dat
       ├─ NtLoadDriver + SeLoadDriverPrivilege
       ├─ 删除服务注册表键
       └─ 标记 DELAY_UNTIL_REBOOT（下次开机清理）
```

## HWID 伪装流程

```
Otae520Spoof (登录时执行一次)
  ├─ spoofer apply --no-nic --no-gpu --no-bios-registry
  │    ├─ 磁盘序列号（内核过滤）
  │    ├─ SMBIOS UUID / 序列号（内存表改写）
  │    └─ 显示器 EDID（注册表覆盖）
  ├─ 备份 MachineGuid → guid_backup.txt
  ├─ 写入全新随机 GUID
  ├─ 注册 Otae520Restore 任务
  └─ 自删

下次开机：
Otae520Restore → 写回原始 MachineGuid → 自删
内存补丁随重启消失 → 机器码完全恢复
```
