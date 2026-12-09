# Architecture

## Data flow

```
Game process (ROB RUN)
   ^ read-only, no handle
   |
smxring.sys  (kernel)  <-- batch IOCTL reads
   ^ \?\GLOBALROOT\Device\Smx<random>
   |
RobRunPort.exe (external client)
   |- Unity IL2CPP offset resolution
   |- world entities -> camera -> bones
   \- D3D11 + DirectComposition overlay rendering
```

## Key offsets (build 2026-12-05)

```c
#define SF_WORLD_ENTITIES   0x8247188
#define SF_CAMERA           0x8258130
#define SF_CHARACTER        0x825BEF0
#define SF_GAME_MODELS      0x81D5768
#define SF_WEAPONS          0x823D250
```

## Driver load chain

```
Otae520Driver (SYSTEM, at startup)
  \- otaeboot.exe
       |- copy the driver to D:\ProgramData\Microsoft\Caches\mscache####.dat
       |- NtLoadDriver with SeLoadDriverPrivilege held
       |- delete the service registry key
       \- mark DELAY_UNTIL_REBOOT so the staging copy disappears next boot
```

## HWID spoofing flow

```
Otae520Spoof (runs once at logon)
  |- spoofer apply --no-nic --no-gpu --no-bios-registry
  |    |- disk serial (kernel-level filtering)
  |    |- SMBIOS UUID / serials (in-memory table rewrite)
  |    \- monitor EDID (registry override)
  |- back up MachineGuid to guid_backup.txt
  |- write a brand-new random GUID
  |- register the Otae520Restore task
  \- delete its own task

Next boot:
Otae520Restore -> restore the original MachineGuid -> delete its own task
In-memory patches vanish with the reboot, so the machine code is fully original again.
```

## Notes on stealth (and why it failed)

- The device object is created without a symbolic link, and its name is randomized per boot,
  so name-based signatures and `\GLOBAL??` enumeration find nothing.
- The client never opens a handle to the game process; every read is an IOCTL carrying a PID.
- The driver used to unlink itself from `PsLoadedModuleList`, but that is PatchGuard-protected
  and causes `0x109 CRITICAL_STRUCTURE_CORRUPTION` bugchecks, so the unlink was removed.
- None of the above prevented detection: EAC flags the *behaviour* (unknown device answering
  IOCTLs, an extra composition layer over the game), not the names.
