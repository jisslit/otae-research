# OTAE — ROB RUN External ESP (Research Archive)

> **Archive notice**: This is a research record of an external ESP implementation targeting a
> Unity IL2CPP game protected by Easy Anti-Cheat (EAC) / Epic Online Services.
> Development has stopped. The code is published for **anti-cheat research and educational
> purposes only**. The accounts used were banned and the architecture was reliably detected —
> this document records *why it failed*, which is more valuable than *how it worked*.

---

## Repository layout

```
kernel/
  smxring/      Kernel read/write driver (IOCTL interface, randomized device name, no symlink)
  rsfilter/     Stealth HWID-spoofer kernel component (signed build)
client/         External ESP client (C, WebView2 + D3D11 overlay)
loader/         neverlose-style launcher (C++20 / ImGui / D3D11)
deploy/         Boot loader, windowless launcher, state monitor script
docs/           Technical documentation
```

---

## Technical highlights

### Kernel read/write driver (smxring)

- Private device name, regenerated on every boot: `\Device\Smx<10 hex digits>`
- **No symbolic link is created** (`\GLOBAL??` stays clean)
- The client opens it via `\\?\GLOBALROOT\Device\<name>`
- Custom IOCTL base (`0x5E`) with a session-key check
- Batch read: many addresses per single IOCTL

### External ESP client

- Holds **no handle** to the game process (all reads go through PID + IOCTL)
- Overlay rendered with WebView2 + DirectComposition
- Window class name and title randomized on every launch
- World entity list, camera and bones resolved through Unity IL2CPP offsets

### Launcher

- neverlose-style UI (ImGui), one-click deploy and reboot
- Deploys: kernel drivers, client, boot tasks, one-shot spoof task
- HWID spoofing toggle backed by a registry value

### HWID spoofing

- **Memory-only vectors** (fully reverted by reboot): disk serial, SMBIOS UUID,
  system/board serial, monitor EDID
- **Persistent vector** (needs explicit restore): `MachineGuid`
- A brand-new random value is generated for every session, then restored automatically
- Deliberately untouched: NIC MAC address (breaks network stack initialization on boot)
  and GPU model (causes black screens and an implausible model mismatch)

---

## Post-mortem

### Detection results

| Session | Survival time | Account outcome |
|---|---|---|
| 1st | ~22 minutes | Permanent ban, 1824 days |
| 2nd | ~20 minutes | Permanent ban, 1824 days |

Ban reason: `Security Violation` — i.e. an **account-level cheat detection**, not an HWID ban.

### Improvements that made no difference

| Change | Outcome |
|---|---|
| Randomized window class / title | Still banned at ~20 minutes |
| Randomized device name, no symlink | No effect |
| Removing the driver from `PsLoadedModuleList` | No effect, and it triggers PatchGuard bugchecks |
| Client never opens a game process handle | No effect |
| Full HWID spoofing | Only defeats hardware bans, not behavioural detection |

### Conclusion

**The "external process + kernel driver memory reads" architecture is reliably detected by EAC.**

The detection point is not a *signature* (name, symbolic link, module list) but *behaviour*:

- An unknown device object answers IOCTL probes
- An extra DirectComposition layer sits on top of the game
- Driver code pages exist in memory but appear in no module list — which is *more* suspicious

### Side finding: the PatchGuard trap

Unlinking the driver from `PsLoadedModuleList` and nulling `DriverObject->DriverSection`
triggers **0x109 CRITICAL_STRUCTURE_CORRUPTION**.

PatchGuard runs a randomized check every 10–60 minutes, so the symptom is an apparently
random bugcheck that is very easy to misdiagnose as failing hardware.
If you want a stable machine, the module cannot be unlinked.

---

## What would actually evade detection

The only viable direction is a **type-1 hypervisor running beneath the OS**:

- Read physical memory through NPT/EPT — no process handles, no device access at all
- Pass data via CPUID traps — no device object, no IOCTL
- Every anti-cheat surface (handle enumeration, device enumeration, module enumeration)
  becomes irrelevant

Difficulties:

- AMD SVM VMCB state initialization is extremely unforgiving
  (this project stalled on the VMRUN triple fault)
- Windows stack validation (`RtlpGetStackLimits`) and exception unwinding
  (`RtlpxVirtualUnwind`) reject code running on a stack that is not a real thread stack,
  so the stack pointer cannot simply be switched
- Without a kernel debugger (WinDbg + a VM) progress is nearly impossible

---

## Legal and ethical notice

This code is published purely as a record of anti-cheat evasion research.
The author does not encourage or support the use of cheats in any online game.
Using cheats violates the terms of service of essentially every online game and can lead
to account and hardware bans.

Published under the MIT license for study and reference only.

---

## License

MIT
