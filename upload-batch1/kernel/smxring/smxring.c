// smxring.c — SmxRing 兼容驱动（RR Studio 外挂的内存后端）
//
// 实现的 IOCTL（与 rr_mem.c 完全一致）：
//   READ(0x901) BASE(0x902) WRITE(0x904) PEB(0x905)
//   QUERY_REGION(0x906) BATCH(0x907) ALLOC(0x909)
//
// 未实现（返回 STATUS_NOT_IMPLEMENTED，客户端会降级）：
//   HIDE(0x908)        摘 EPROCESS 链表需要版本相关偏移
//   GET_CONTEXT(0x90D) 需要遍历目标线程取上下文
//
// 设计要点：
//   · 只读写目标进程内存，不注入、不 hook、不改游戏代码
//   · 会话密钥（RingToken）校验，避免被其它软件调用
//   · 设备名 / IOCTL 基数在 smxring.h 里可改，改掉即脱离公开特征

#include "smxring.h"

static SMX_STATE g_State;
static PDEVICE_OBJECT g_Device = NULL;

// ntifs.h 已声明 Zw* 系列，但 PsGetProcessPeb / PsGetProcessSectionBaseAddress
// 在部分 WDK 版本里没有声明。缺声明时编译器会按 int（32 位）处理返回值，
// 导致 64 位指针被截断 —— 这是 0x50 蓝屏的真正原因，必须显式声明。
extern PVOID    NTAPI PsGetProcessSectionBaseAddress(PEPROCESS Process);
extern PVOID    NTAPI PsGetProcessPeb(PEPROCESS Process);

// MmCopyVirtualMemory 未在公开头文件中声明，手动声明
extern NTSTATUS NTAPI MmCopyVirtualMemory(
    PEPROCESS SourceProcess, PVOID SourceAddress,
    PEPROCESS TargetProcess, PVOID TargetAddress,
    SIZE_T BufferSize, KPROCESSOR_MODE PreviousMode, PSIZE_T ReturnSize);

// ─────────────────────────── 会话密钥 ───────────────────────────
static NTSTATUS SmxLoadOrCreateToken(VOID)
{
    UNICODE_STRING path;
    UNICODE_STRING valueName;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    UCHAR buffer[16];
    ULONG resultLength = 0;
    NTSTATUS status;
    ULONG token;

    RtlInitUnicodeString(&path, SMX_REG_PATH);
    RtlInitUnicodeString(&valueName, SMX_REG_VALUE);
    InitializeObjectAttributes(&oa, &path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwOpenKey(&key, KEY_READ | KEY_WRITE, &oa);
    if (!NT_SUCCESS(status)) {
        status = ZwCreateKey(&key, KEY_READ | KEY_WRITE, &oa, 0, NULL,
                             REG_OPTION_NON_VOLATILE, NULL);
        if (!NT_SUCCESS(status)) return status;
    }

    RtlZeroMemory(buffer, sizeof(buffer));
    status = ZwQueryValueKey(key, &valueName, KeyValuePartialInformation,
                             buffer, sizeof(buffer), &resultLength);

    if (NT_SUCCESS(status)) {
        PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
        if (info->Type == REG_DWORD && info->DataLength == sizeof(ULONG)) {
            token = *(PULONG)info->Data;
            if (token) {
                g_State.Token = token;
                g_State.Ready = TRUE;
                ZwClose(key);
                DbgPrint("[smx] reuse existing token 0x%08X\n", token);
                return STATUS_SUCCESS;
            }
        }
    }

    // 没有就生成一个（用 TSC 做种子，避免依赖已被内联化的 KeQueryInterruptTime）
    token = (ULONG)(__rdtsc() ^ (ULONG)(ULONG_PTR)PsGetCurrentProcess());
    if (!token) token = 0x534D5852;   // "SMXR"

    status = ZwSetValueKey(key, &valueName, 0, REG_DWORD, &token, sizeof(token));
    ZwClose(key);
    if (!NT_SUCCESS(status)) return status;

    g_State.Token = token;
    g_State.Ready = TRUE;
    DbgPrint("[smx] generated token 0x%08X\n", token);
    return STATUS_SUCCESS;
}

// ─────────────────────────── 内存读写 ───────────────────────────
// ★ 关键设计：MmCopyVirtualMemory 的 PreviousMode 必须是 UserMode（源地址是
//   目标进程的用户态 VA），但 UserMode 下目的地也必须是用户态地址——
//   而 METHOD_BUFFERED 给我们的 SystemBuffer 是内核内存，会返回 998。
//   所以先在本进程分配一块用户态中转缓冲区，两次拷贝完成跨进程读写。

static KMUTEX   g_CopyLock;
static PVOID    g_UserBuf = NULL;          // 位于调用者进程的用户态地址
static PEPROCESS g_UserBufOwner = NULL;
static const SIZE_T USER_BUF_SIZE = 0x10000;

static VOID FreeUserBufferLocked(VOID)
{
    if (!g_UserBuf) return;
    if (g_UserBufOwner && g_UserBufOwner != PsGetCurrentProcess()) {
        KAPC_STATE apc;
        KeStackAttachProcess(g_UserBufOwner, &apc);
        PVOID base = g_UserBuf;
        SIZE_T size = 0;
        ZwFreeVirtualMemory(ZwCurrentProcess(), &base, &size, MEM_RELEASE);
        KeUnstackDetachProcess(&apc);
    } else {
        PVOID base = g_UserBuf;
        SIZE_T size = 0;
        ZwFreeVirtualMemory(ZwCurrentProcess(), &base, &size, MEM_RELEASE);
    }
    ObDereferenceObject(g_UserBufOwner);
    g_UserBuf = NULL;
    g_UserBufOwner = NULL;
}

static NTSTATUS EnsureUserBufferLocked(VOID)
{
    PEPROCESS current = PsGetCurrentProcess();
    if (g_UserBuf && g_UserBufOwner == current) return STATUS_SUCCESS;

    FreeUserBufferLocked();

    PVOID baseAddress = NULL;
    SIZE_T regionSize = USER_BUF_SIZE;
    NTSTATUS status = ZwAllocateVirtualMemory(ZwCurrentProcess(), &baseAddress, 0,
                                              &regionSize, MEM_COMMIT | MEM_RESERVE,
                                              PAGE_READWRITE);
    if (!NT_SUCCESS(status)) return status;

    ObReferenceObject(current);
    g_UserBuf = baseAddress;
    g_UserBufOwner = current;
    return STATUS_SUCCESS;
}

// 跨进程拷贝：kernelBuf（IOCTL 系统缓冲区） <-> targetVa（目标进程用户态地址）
static NTSTATUS SmxCopyInProcess(HANDLE Pid, PVOID TargetVa, PVOID KernelBuffer,
                                 SIZE_T Size, BOOLEAN Write)
{
    PEPROCESS target = NULL;
    NTSTATUS status;
    SIZE_T copied = 0;

    // 目标地址必须在用户态范围，否则 MmCopyVirtualMemory 会按内核地址处理
    if ((ULONG_PTR)TargetVa < 0x10000u || (ULONG_PTR)TargetVa > 0x00007FFFFFFFFFFFULL)
        return STATUS_INVALID_PARAMETER;
    if (Size == 0 || Size > USER_BUF_SIZE) return STATUS_INVALID_PARAMETER;

    status = PsLookupProcessByProcessId(Pid, &target);
    if (!NT_SUCCESS(status)) return status;

    KeWaitForSingleObject(&g_CopyLock, Executive, KernelMode, FALSE, NULL);

    status = EnsureUserBufferLocked();
    if (!NT_SUCCESS(status)) {
        KeReleaseMutex(&g_CopyLock, FALSE);
        ObDereferenceObject(target);
        return status;
    }

    if (Write) {
        RtlCopyMemory(g_UserBuf, KernelBuffer, Size);
        status = MmCopyVirtualMemory(PsGetCurrentProcess(), g_UserBuf,
                                     target, TargetVa, Size, UserMode, &copied);
    } else {
        status = MmCopyVirtualMemory(target, TargetVa,
                                     PsGetCurrentProcess(), g_UserBuf, Size, UserMode, &copied);
        if (copied) RtlCopyMemory(KernelBuffer, g_UserBuf, copied);
    }

    KeReleaseMutex(&g_CopyLock, FALSE);
    ObDereferenceObject(target);

    if (NT_SUCCESS(status) && copied != Size) return STATUS_PARTIAL_COPY;
    return status;
}
// ─────────────────────────── IOCTL 处理 ───────────────────────────
static NTSTATUS SmxDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION stack;
    ULONG code = 0;
    ULONG inLen = 0;
    ULONG outLen = 0;
    PVOID buffer = NULL;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG bytesOut = 0;
    SMX_CMD cmd;
    PEPROCESS target = NULL;
    KAPC_STATE apc;
    SMX_REGION_OUT region;
    MEMORY_BASIC_INFORMATION mbi;
    SIZE_T returned = 0;
    NTSTATUS queryStatus;
    PVOID baseAddress = NULL;
    SIZE_T regionSize = 0;
    UINT64 value64 = 0;
    NTSTATUS allocStatus;
    PSMX_BATCH_REQ req = NULL;
    PUCHAR data = NULL;
    PUCHAR flags = NULL;
    BOOLEAN anyOk = FALSE;
    ULONG i = 0;
    SIZE_T copied = 0;
    NTSTATUS readStatus;
    SMX_BATCH_ITEM *item = NULL;

    UNREFERENCED_PARAMETER(DeviceObject);

    stack    = IoGetCurrentIrpStackLocation(Irp);
    code     = stack->Parameters.DeviceIoControl.IoControlCode;
    inLen    = stack->Parameters.DeviceIoControl.InputBufferLength;
    outLen   = stack->Parameters.DeviceIoControl.OutputBufferLength;
    buffer   = Irp->AssociatedIrp.SystemBuffer;

    if (!g_State.Ready) { status = STATUS_DEVICE_NOT_READY; goto done; }
    if (inLen < sizeof(SMX_CMD) || !buffer) { status = STATUS_BUFFER_TOO_SMALL; goto done; }

    // 命令头先取本地副本——之后 SystemBuffer 要当数据区用
    RtlZeroMemory(&cmd, sizeof(cmd));
    RtlCopyMemory(&cmd, buffer, sizeof(cmd));

    if (cmd.MagicKey != g_State.Token) {
        DbgPrint("[smx] token mismatch (got 0x%08X)\n", cmd.MagicKey);
        status = STATUS_INVALID_PARAMETER;
        goto done;
    }

    switch (code) {

    case SMX_MKCTL(SMX_FN_READ):
        if (!cmd.ProcessId || !cmd.Address || cmd.Size == 0
            || cmd.Size > SMX_MAX_READ || outLen < cmd.Size) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = SmxCopyInProcess((HANDLE)(ULONG_PTR)cmd.ProcessId,
                                  (PVOID)cmd.Address, buffer, cmd.Size, FALSE);
        if (NT_SUCCESS(status)) bytesOut = (ULONG)cmd.Size;
        break;

    case SMX_MKCTL(SMX_FN_WRITE):
        if (!cmd.ProcessId || !cmd.Address || cmd.Size == 0
            || cmd.Size > SMX_MAX_READ || inLen < sizeof(SMX_CMD) + cmd.Size) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = SmxCopyInProcess((HANDLE)(ULONG_PTR)cmd.ProcessId,
                                  (PVOID)cmd.Address,
                                  (PUCHAR)buffer + sizeof(SMX_CMD), cmd.Size, TRUE);
        break;

    case SMX_MKCTL(SMX_FN_BASE):
        if (outLen < sizeof(UINT64)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd.ProcessId, &target);
        if (NT_SUCCESS(status)) {
            value64 = (UINT64)PsGetProcessSectionBaseAddress(target);
            ObDereferenceObject(target);
            target = NULL;
            if (value64) {
                RtlCopyMemory(buffer, &value64, sizeof(value64));
                bytesOut = sizeof(value64);
            } else {
                status = STATUS_NOT_FOUND;
            }
        }
        break;

    case SMX_MKCTL(SMX_FN_PEB):
        if (outLen < sizeof(UINT64)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd.ProcessId, &target);
        if (NT_SUCCESS(status)) {
            value64 = (UINT64)PsGetProcessPeb(target);
            ObDereferenceObject(target);
            target = NULL;
            if (value64) {
                RtlCopyMemory(buffer, &value64, sizeof(value64));
                bytesOut = sizeof(value64);
            } else {
                status = STATUS_NOT_FOUND;
            }
        }
        break;

    case SMX_MKCTL(SMX_FN_QUERY_REGION):
        if (outLen < sizeof(SMX_REGION_OUT)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd.ProcessId, &target);
        if (!NT_SUCCESS(status)) break;

        KeStackAttachProcess(target, &apc);
        RtlZeroMemory(&mbi, sizeof(mbi));
        queryStatus = ZwQueryVirtualMemory(ZwCurrentProcess(), (PVOID)cmd.Address,
                                           MemoryBasicInformation, &mbi, sizeof(mbi), &returned);
        KeUnstackDetachProcess(&apc);
        ObDereferenceObject(target);
        target = NULL;

        if (NT_SUCCESS(queryStatus) || queryStatus == STATUS_BUFFER_OVERFLOW) {
            RtlZeroMemory(&region, sizeof(region));
            region.Base    = (UINT64)mbi.BaseAddress;
            region.Size    = (UINT64)mbi.RegionSize;
            region.State   = mbi.State;
            region.Protect = mbi.Protect;
            region.Type    = mbi.Type;
            RtlCopyMemory(buffer, &region, sizeof(region));
            bytesOut = sizeof(region);
            status = STATUS_SUCCESS;
        } else {
            status = queryStatus;
        }
        break;

    case SMX_MKCTL(SMX_FN_ALLOC):
        if (outLen < sizeof(UINT64)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        if (!cmd.ProcessId || !cmd.Size || cmd.Size > 0x2000000) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd.ProcessId, &target);
        if (!NT_SUCCESS(status)) break;

        baseAddress = NULL;
        regionSize  = cmd.Size;
        KeStackAttachProcess(target, &apc);
        allocStatus = ZwAllocateVirtualMemory(ZwCurrentProcess(), &baseAddress, 0,
                                              &regionSize, MEM_COMMIT | MEM_RESERVE,
                                              (cmd.Address ? (ULONG)cmd.Address : PAGE_READWRITE));
        KeUnstackDetachProcess(&apc);
        ObDereferenceObject(target);
        target = NULL;

        if (NT_SUCCESS(allocStatus) && baseAddress) {
            value64 = (UINT64)baseAddress;
            RtlCopyMemory(buffer, &value64, sizeof(value64));
            bytesOut = sizeof(value64);
            status = STATUS_SUCCESS;
        } else {
            status = allocStatus;
        }
        break;

    case SMX_MKCTL(SMX_FN_BATCH):
        if (inLen < sizeof(SMX_BATCH_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        req = (PSMX_BATCH_REQ)buffer;
        // 分点返回不同状态码，便于定位失败原因
        if (req->MagicKey != g_State.Token)                { status = STATUS_ACCESS_DENIED;   break; }
        if (req->Count == 0 || req->Count > SMX_BATCH_MAX) {
            // 诊断：把驱动实际看到的数值回传（魔数校验已通过，说明头部对齐没问题）
            if (outLen >= 16) {
                UINT32 diag[4];
                diag[0] = req->Count;
                diag[1] = req->Total;
                diag[2] = inLen;
                diag[3] = (UINT32)sizeof(SMX_BATCH_REQ);
                RtlCopyMemory(buffer, diag, sizeof(diag));
                bytesOut = sizeof(diag);
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_INVALID_PARAMETER;
            }
            break;
        }
        if (req->Total > SMX_BATCH_BUDGET)                 { status = STATUS_BUFFER_OVERFLOW; break; }
        if (outLen < req->Total + req->Count) { status = STATUS_BUFFER_TOO_SMALL; break; }

        // ★ 关键：输入和输出共用同一块 SystemBuffer，
        //   所以必须先把命令头和条目拷到局部变量，再清输出区，否则会把自己清掉
        {
            ULONG batchPid   = req->ProcessId;
            ULONG batchCount = req->Count;
            ULONG batchTotal = req->Total;
            SMX_BATCH_ITEM items[SMX_BATCH_MAX];

            if (batchCount > SMX_BATCH_MAX) { status = STATUS_INVALID_PARAMETER; break; }
            RtlCopyMemory(items, req->Items, batchCount * sizeof(SMX_BATCH_ITEM));

            data  = (PUCHAR)buffer;
            flags = data + batchTotal;
            RtlZeroMemory(data, batchTotal + batchCount);

            anyOk = FALSE;
            for (i = 0; i < batchCount; i++) {
                item = &items[i];
                if (item->Offset + item->Size > batchTotal) continue;
                if (item->Address < 0x10000u || item->Address > 0x00007FFFFFFFFFFFULL) continue;
                readStatus = SmxCopyInProcess((HANDLE)(ULONG_PTR)batchPid, (PVOID)item->Address,
                                              data + item->Offset, item->Size, FALSE);
                if (NT_SUCCESS(readStatus)) {
                    flags[i] = 1;
                    anyOk = TRUE;
                }
            }

            bytesOut = batchTotal + batchCount;
            status = anyOk ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
        }
        break;

    case SMX_MKCTL(SMX_FN_HIDE):
        status = STATUS_NOT_IMPLEMENTED;
        break;

    case SMX_MKCTL(SMX_FN_GET_CONTEXT):
        status = STATUS_NOT_IMPLEMENTED;
        break;

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

done:
    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = bytesOut;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

// ─────────────────────────── 创建 / 关闭 / 卸载 ───────────────────────────
static NTSTATUS SmxCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static VOID SmxUnload(PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING symlink;
    UNREFERENCED_PARAMETER(DriverObject);

    RtlInitUnicodeString(&symlink, SMX_SYMLINK_NAME);
    IoDeleteSymbolicLink(&symlink);

    if (g_Device) {
        IoDeleteDevice(g_Device);
        g_Device = NULL;
    }
    DbgPrint("[smx] unloaded\n");
}

// ─────────────────────────── 自删痕 ───────────────────────────
// 加载完成后删除服务键与磁盘文件，只留内存中的驱动镜像。
// 这是 HexSync 的核心手法之一：EAC 枚举服务/文件时什么也看不到。
// 可通过 HKLM\SYSTEM\Nx7fK2p\Clean = 0 关闭（测试用）。
static VOID SmxSelfClean(VOID)
{
    UNICODE_STRING  regPath;
    UNICODE_STRING  valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE          svcKey = NULL;
    UCHAR           buf[768];
    ULONG           len = 0;
    WCHAR           imagePath[512];
    ULONG           i;

    if (g_State.SelfCleaned) return;

    // 先看开关：Clean = 0 表示跳过自删痕
    RtlInitUnicodeString(&regPath, SMX_REG_PATH);
    RtlInitUnicodeString(&valName, L"Clean");
    InitializeObjectAttributes(&oa, &regPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&svcKey, KEY_READ, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(svcKey, &valName, KeyValuePartialInformation,
                                       buf, sizeof(buf), &len))) {
            PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if (info->Type == REG_DWORD && info->DataLength == sizeof(ULONG)) {
                if (*(PULONG)info->Data == 0) {
                    DbgPrint("[smx] 自删痕已通过注册表关闭\n");
                    ZwClose(svcKey);
                    return;
                }
            }
        }
        ZwClose(svcKey);
        svcKey = NULL;
    }

    // 1) 从服务键读出自身文件路径
    RtlInitUnicodeString(&regPath,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\smxring");
    InitializeObjectAttributes(&oa, &regPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&svcKey, KEY_READ | DELETE, &oa))) {
        RtlInitUnicodeString(&valName, L"ImagePath");
        len = 0;
        if (NT_SUCCESS(ZwQueryValueKey(svcKey, &valName, KeyValuePartialInformation,
                                       buf, sizeof(buf), &len))) {
            PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if ((info->Type == REG_SZ || info->Type == REG_EXPAND_SZ) &&
                info->DataLength > 0 && info->DataLength < sizeof(imagePath) - sizeof(WCHAR)) {
                ULONG chars = info->DataLength / sizeof(WCHAR);
                RtlCopyMemory(imagePath, info->Data, info->DataLength);
                imagePath[chars] = 0;

                // 去掉 \??\ 前缀，得到真实的 DOS 路径
                {
                    PWSTR p = imagePath;
                    if (p[0] == L'\\' && p[1] == L'?' && p[2] == L'?' && p[3] == L'\\') p += 4;

                    {
                        UNICODE_STRING    filePath;
                        OBJECT_ATTRIBUTES foa;
                        HANDLE            fh = NULL;
                        IO_STATUS_BLOCK   iosb;
                        FILE_DISPOSITION_INFORMATION disp;

                        RtlInitUnicodeString(&filePath, p);
                        InitializeObjectAttributes(&foa, &filePath,
                            OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

                        if (NT_SUCCESS(ZwOpenFile(&fh, DELETE, &foa, &iosb,
                                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                                  FILE_OPEN))) {
                            NTSTATUS dst;
                            /* 镜像已映射，普通删除会被拒绝。
                             * 用 POSIX 语义（Win10 1709+）：立即摘除目录项，
                             * 句柄全部关闭后再真正释放磁盘空间。 */
                            {
                                FILE_DISPOSITION_INFORMATION_EX dispex;
                                /* 只用 DELETE + POSIX_SEMANTICS。
                                 * 不要加 0x4 (FORCE_IMAGE_SECTION_CHECK)：
                                 * 那个标志会强制检查镜像分段并拒绝删除已映射文件。 */
                                dispex.Flags = 0x1   /* DELETE */
                                             | 0x2   /* POSIX_SEMANTICS */
                                             | 0x10; /* IGNORE_READONLY */
                                dst = ZwSetInformationFile(fh, &iosb, &dispex, sizeof(dispex),
                                                           (FILE_INFORMATION_CLASS)64);
                            }
                            if (!NT_SUCCESS(dst)) {
                                disp.DeleteFile = TRUE;
                                dst = ZwSetInformationFile(fh, &iosb, &disp, sizeof(disp),
                                                           FileDispositionInformation);
                            }
                            ZwClose(fh);
                            DbgPrint("[smx] 删除自身文件 0x%08X\n", dst);
                        } else {
                            DbgPrint("[smx] 打开自身文件失败\n");
                        }
                    }
                }
            }
        }
        // 2) 删服务键（关键：否则注册表里留痕）
        if (NT_SUCCESS(ZwDeleteKey(svcKey))) {
            DbgPrint("[smx] 已删除服务键\n");
        }
        ZwClose(svcKey);
    }

    g_State.SelfCleaned = TRUE;
}

// ─────────────────────────── 摘除模块链表 ───────────────────────────
// DriverObject->DriverSection 指向本驱动的 LDR_DATA_TABLE_ENTRY，
// 把自己从三条链上摘掉（InLoadOrder / InMemoryOrder / InInitializationOrder），
// 之后 PsLoadedModuleList 枚举不到本驱动。
// 注意：摘除后无法再动态卸载（sc stop 会失败），这是预期行为。
// WDK 未完整暴露该结构，只声明用到的前缀字段（与系统布局一致）
typedef struct _SMX_LDR_ENTRY {
    LIST_ENTRY     InLoadOrderLinks;
    LIST_ENTRY     InMemoryOrderLinks;
    LIST_ENTRY     InInitializationOrderLinks;
    PVOID          DllBase;
    PVOID          EntryPoint;
    ULONG          SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
} SMX_LDR_ENTRY, *PSMX_LDR_ENTRY;

static VOID SmxUnlinkModule(PDRIVER_OBJECT DriverObject)
{
    PSMX_LDR_ENTRY entry;
    PLIST_ENTRY           links[3];
    int                   i;

    if (!DriverObject || !DriverObject->DriverSection) return;

    entry = (PSMX_LDR_ENTRY)DriverObject->DriverSection;

    links[0] = &entry->InLoadOrderLinks;
    links[1] = &entry->InMemoryOrderLinks;
    links[2] = &entry->InInitializationOrderLinks;

    /* 结构健全性检查：DllBase 必须是内核地址，链表指针也必须是内核地址，
     * 不满足就整段跳过——宁可留痕也不要点坏内存。 */
    if (!entry->DllBase || (ULONG_PTR)entry->DllBase < 0xFFFF000000000000ULL) {
        DbgPrint("[smx] 摘链跳过：DriverSection 结构异常\n");
        return;
    }

    for (i = 0; i < 3; i++) {
        PLIST_ENTRY e = links[i];
        if (e->Flink && e->Blink && e->Flink != e &&
            (ULONG_PTR)e->Flink >= 0xFFFF000000000000ULL &&
            (ULONG_PTR)e->Blink >= 0xFFFF000000000000ULL) {
            e->Blink->Flink = e->Flink;
            e->Flink->Blink = e->Blink;
            e->Flink = e;
            e->Blink = e;
        }
    }

    DbgPrint("[smx] 已从模块链表摘除\n");
}

// ─────────────────────────── 延时清理线程 ───────────────────────────
// 不能在 DriverEntry 里同步删键/摘链：
//   - SCM 此时仍持有服务键句柄
//   - 加载器仍在处理本驱动的 LDR 表项
// 放到独立系统线程里延时 5 秒执行，等加载流程彻底结束。
static VOID SmxCleanupThread(PVOID Context)
{
    LARGE_INTEGER delay;
    PDRIVER_OBJECT drv = (PDRIVER_OBJECT)Context;

    delay.QuadPart = -50000000LL;   /* 5 秒（100ns 单位，负数=相对） */
    KeDelayExecutionThread(KernelMode, FALSE, &delay);

    SmxSelfClean();
    /* PatchGuard 保护 PsLoadedModuleList：摘链会触发 0x109 蓝屏，已移除 */
    /* SmxUnlinkModule(drv); */

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID SmxScheduleCleanup(PDRIVER_OBJECT DriverObject)
{
    HANDLE thread = NULL;
    NTSTATUS status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL,
                                           NULL, NULL, SmxCleanupThread, DriverObject);
    if (NT_SUCCESS(status) && thread) {
        ZwClose(thread);
        DbgPrint("[smx] 清理任务已排入系统线程\n");
    } else {
        DbgPrint("[smx] 创建清理线程失败 0x%08X\n", status);
    }
}
// ─────────────────────────── 入口 ───────────────────────────
#include "_devname_helper.inc"

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING devName;
    UNICODE_STRING symName;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(RegistryPath);
    KeInitializeMutex(&g_CopyLock, 0);
    DbgPrint("[smx] ==== SmxRing compatible driver start ====\n");

    status = SmxLoadOrCreateToken();
    if (!NT_SUCCESS(status)) {
        DbgPrint("[smx] token init failed 0x%08X\n", status);
        return status;
    }

    {
        WCHAR nameBuf[64];
        SmxMakeDeviceName(nameBuf, 64, DriverObject);
        RtlInitUnicodeString(&devName, nameBuf);
        SmxStoreDeviceName(nameBuf);
        DbgPrint("[smx] device name set\n");
    }

    status = IoCreateDevice(DriverObject, 0, &devName, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &g_Device);
    if (!NT_SUCCESS(status)) {
        DbgPrint("[smx] IoCreateDevice failed 0x%08X\n", status);
        return status;
    }

    /* 刻意不创建符号链接：GLOBAL?? 里不留任何条目 */
    RtlInitUnicodeString(&symName, L"");

    g_Device->Flags |= DO_BUFFERED_IO;
    g_Device->Flags &= ~DO_DEVICE_INITIALIZING;

    DriverObject->DriverUnload = SmxUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE]         = SmxCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = SmxCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = SmxDeviceControl;

    DbgPrint("[smx] ready, token=0x%08X\n", g_State.Token);

    SmxScheduleCleanup(DriverObject);   // 延时执行：自删痕 + 摘除模块链表
    return STATUS_SUCCESS;
}
