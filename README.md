# OTAE — ROB RUN External ESP (Research Archive)

> **Archive notice**
> This repository is a research record of an external ESP implementation targeting a Unity
> IL2CPP game protected by Easy Anti-Cheat (EAC) and Epic Online Services (EOS).
>
> Development has stopped. The accounts used were banned and the architecture was reliably
> detected. This document records **why it failed**, which is more useful than **how it worked**.
>
> Published for anti-cheat research and educational purposes only.

---

## Repository layout

```
kernel/
  smxring/      Kernel read/write driver (IOCTL interface, randomized device name, no symlink)
  rsfilter/     HWID spoofer kernel component (signed build)
client/         External ESP client (C, WebView2 + D3D11 overlay)
loader/         neverlose-style launcher (C++20 / ImGui / D3D11)
deploy/         Boot loader, windowless launcher, state monitor
docs/           Technical documentation
```

---

## Technical overview

### Kernel read/write driver (smxring)

- Private device name regenerated on every boot: `\Device\Smx<10 random hex digits>`
- **No symbolic link is created**, so the DOS device namespace stays clean
- The client opens it through `\\?\GLOBALROOT\Device\<name>`
- Custom IOCTL base (`0x5E`) with a session-key check
- Batch reads: multiple addresses resolved per single IOCTL round trip

### External ESP client

- Holds **no handle** to the game process; every read is an IOCTL carrying a PID
- Overlay rendered with WebView2 and DirectComposition
- Window class name and window title are randomized on each launch
- World entities, camera and bone data are resolved through Unity IL2CPP offsets

### Launcher

- neverlose-style interface built with ImGui
- One-click driver deployment followed by a reboot
- Deploys the drivers, the client, the boot task and a one-shot spoof task
- HWID spoofing toggle backed by a registry value

### HWID spoofing

| Vector | Type | Reverted by reboot |
|---|---|---|
| Disk serial | In-memory patch | Yes |
| SMBIOS UUID | In-memory table rewrite | Yes |
| System / board serial | In-memory table rewrite | Yes |
| Monitor EDID | Registry override | Yes |
| `MachineGuid` | Registry value | Yes, via a restore task |

A brand-new random value is generated for every session, then restored automatically.

Deliberately left untouched:

- **NIC MAC address** — rewriting it broke network stack initialization on boot
- **GPU model** — caused black screens and an implausible model mismatch

---

## Post-mortem

### Detection results

| Session | Survival time | Outcome |
|---|---|---|
| 1st | ~22 minutes | Permanent ban, 1824 days |
| 2nd | ~20 minutes | Permanent ban, 1824 days |

Ban reason: `Security Violation` — an account-level cheat detection, not an HWID ban.

### Improvements that made no difference

| Change | Result |
|---|---|
| Randomized window class / title | Still banned at ~20 minutes |
| Randomized device name, no symbolic link | No effect |
| Driver unlinked from `PsLoadedModuleList` | No effect, and it triggers PatchGuard bugchecks |
| Client never opens a game process handle | No effect |
| Full HWID spoofing | Only defeats hardware bans, not behavioural detection |

### Conclusion

**The "external process + kernel driver memory reads" architecture is reliably detected by EAC.**

The detection point is not a signature (name, symbolic link, module list) but behaviour:

- An unknown device object answers IOCTL probes
- An extra DirectComposition layer sits above the game
- Driver code pages exist in memory while appearing in no module list, which is *more* suspicious

### Side finding: the PatchGuard trap

Unlinking a driver from `PsLoadedModuleList` and nulling `DriverObject->DriverSection`
triggers **0x109 CRITICAL_STRUCTURE_CORRUPTION**.

PatchGuard performs a randomized check every 10 to 60 minutes, so the symptom is an apparently
random bugcheck that is easily misdiagnosed as failing hardware.
A stable machine cannot unlink its own module.

---

## What would actually evade detection

The only viable direction is a **type-1 hypervisor running beneath the operating system**:

- Read physical memory through NPT/EPT, producing no process handles and no device access
- Pass data through CPUID traps, producing no device object and no IOCTL traffic
- Every anti-cheat surface (handle enumeration, device enumeration, module enumeration)
  becomes irrelevant

Difficulties encountered:

- AMD SVM VMCB state initialization is extremely unforgiving
  (this project stalled on a VMRUN triple fault)
- Windows stack validation (`RtlpGetStackLimits`) and exception unwinding
  (`RtlpxVirtualUnwind`) reject code running on anything that is not a real thread stack,
  so the stack pointer cannot simply be switched
- Without a kernel debugger (WinDbg plus a virtual machine) progress is nearly impossible

---

## Legal and ethical notice

This code is published purely as a record of anti-cheat evasion research.
The author does not encourage or support the use of cheats in any online game.
Using cheats violates the terms of service of essentially every online game and may result
in account and hardware bans.

Published under the MIT license for study and reference only.

---

## License

MIT
