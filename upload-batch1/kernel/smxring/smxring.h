// smxring.h — 私有协议版（设备名/IOCTL 码全部随机化）
//
// 与公开版本的区别（这是隐蔽性的核心）：
//   公开: \Device\SmxRing / 0x3B2404...   ← 任何反作弊都能按名匹配
//   私有: \Device\Nx7fK2pQ / 0x5E38C7...  ← 无人见过
//
// 客户端 rr_mem.c 必须同步修改，否则握手不上。

#pragma once
#include <ntifs.h>

// ─────────────── 指纹配置（随机化）───────────────
#define SMX_DEVICE_NAME      L"\\Device\\Nx7fK2pQ"
#define SMX_SYMLINK_NAME     L"\\DosDevices\\Nx7fK2pQ"
#define SMX_REG_PATH         L"\\Registry\\Machine\\System\\Nx7fK2p"
#define SMX_REG_VALUE        L"Tok"
#define SMX_SERVICE_NAME     L"smxring"          // 服务名（自删痕用）

// IOCTL = (SMX_CTL_BASE << 16) | (function << 2)
// 换掉公开的 0x3B，改成 0x5E
#define SMX_CTL_BASE         0x5Eu

#define SMX_FN_READ          0x901u
#define SMX_FN_BASE          0x902u
#define SMX_FN_WRITE         0x904u
#define SMX_FN_PEB           0x905u
#define SMX_FN_QUERY_REGION  0x906u
#define SMX_FN_BATCH         0x907u
#define SMX_FN_HIDE          0x908u
#define SMX_FN_ALLOC         0x909u
#define SMX_FN_GET_CONTEXT   0x90Du

#define SMX_MKCTL(f)  ((ULONG)((SMX_CTL_BASE << 16) | ((f) << 2)))

// ─────────────── 协议结构 ───────────────
#pragma pack(push, 1)

typedef struct _SMX_CMD {
    ULONG     MagicKey;
    ULONG     ProcessId;
    ULONG_PTR Address;
    SIZE_T    Size;
} SMX_CMD, *PSMX_CMD;

typedef struct _SMX_BATCH_ITEM {
    UINT64 Address;
    UINT32 Size;
    UINT32 Offset;
} SMX_BATCH_ITEM;

#define SMX_BATCH_MAX 64

typedef struct _SMX_BATCH_REQ {
    ULONG          MagicKey;
    ULONG          ProcessId;
    ULONG          Count;
    ULONG          Total;
    SMX_BATCH_ITEM Items[SMX_BATCH_MAX];
} SMX_BATCH_REQ, *PSMX_BATCH_REQ;

typedef struct _SMX_REGION_OUT {
    UINT64 Base;
    UINT64 Size;
    ULONG  State;
    ULONG  Protect;
    ULONG  Type;
    ULONG  Pad;
} SMX_REGION_OUT;

#pragma pack(pop)

#define SMX_MAX_READ      0x10000u
#define SMX_BATCH_BUDGET  0xF000u

typedef struct _SMX_STATE {
    ULONG   Token;
    BOOLEAN Ready;
    BOOLEAN SelfCleaned;     // 已执行自删痕
    UINT8   Pad[2];
} SMX_STATE, *PSMX_STATE;
