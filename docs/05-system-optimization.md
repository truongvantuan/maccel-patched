# Fedora desktop optimization (done alongside the driver work)

The same sessions that produced this driver also audited and tuned the
whole desktop on the HP EliteDesk 405 G6 (Ryzen 7 4750G, 32 GB, NVMe,
Radeon Vega, G305, 1440p144). Goal: stable, smooth, high-performance daily
development use. **Guiding rule applied throughout: no stability-sacrificing
tweaks** — no `mitigations=off`, no `split_lock_mitigate=0`, no SELinux/
firewall disabling, THP stays at `madvise`.

> Machine-specific details below describe *this* desktop. The driver work
> in the other documents does not depend on them.

## Kernel and scheduler

- Running kernel: koon `7.3.9-300.koon…` (BORE scheduler, HZ=1000, full
  preemption, NTSYNC, sched_ext capable) as GRUB default; official Fedora
  kernel kept as fallback.
- `nmi_watchdog=0` in `/etc/kernel/cmdline` and all grubby entries;
  soft watchdog kept (`kernel.watchdog=1`, thresh 10) for diagnostics.
- NUMA balancing off (single-node desktop), autogroup on,
  util-clamp min/max 1024 (no util-clamp guessing games).

### Scheduler decision: BORE (daily) vs scx_lavd

Evaluated both on this homogeneous 8C/16T AC-powered desktop:

| | BORE (chosen daily) | `scx_lavd --performance` |
| --- | --- | --- |
| Mechanism | In-kernel (koon `CONFIG_SCHED_BORE=y`) | sched_ext BPF + userspace daemon |
| Moving parts | None | Daemon, BPF load, BTF dependency |
| Failure mode | — | Auto-falls back to BORE on exit |
| Responsiveness | Excellent at 16 threads | Best-in-class explicit latency prioritization |

Decision: **BORE daily** (`scx-lavd.service` installed but disabled,
`sched_ext` state `disabled`, verified after reboot). Switch back anytime:

```bash
sudo systemctl enable --now scx-lavd   # scx_lavd --performance
```

Avoid on this desktop: `--autopilot/--balanced/--powersave` (core
compaction latency variability), experimental LAVD flags, running
`scx_loader`/TLP/auto-cpufreq alongside.

## CPU / tuned profile

Custom tuned profile copied from throughput-performance:

- `/etc/tuned/profiles/desktop-performance/tuned.conf` — governor
  `performance`, EPP `performance`, boost 1, dirty ratio/background 10/3,
  NVMe readahead 128 KiB, **no C-state pinning** (chosen to avoid idle heat;
  if idle heat appears, change only EPP to `balance_performance`).
- `/etc/tuned/ppd.conf` maps PPD `performance` → `desktop-performance`
  (backup `ppd.conf.bak`).
- Verified: `amd-pstate-epp`, all 16 CPUs performance/performance,
  ~4 GHz clocks, boost on.

## Memory / sysctl (`/etc/sysctl.d/99-desktop-performance.conf`)

| Setting | Value | Why |
| --- | --- | --- |
| `vm.swappiness` | 10 | Prefer RAM (32 GB), sane zram use |
| `vm.page-cluster` | 0 | Optimal for zram swap |
| `vm.dirty_ratio` / `dirty_background_ratio` | 10 / 3 | Earlier writeback, less latency spikes |
| `vm.max_map_count` | 2147483642 | Large dev workloads / games |
| `fs.inotify.max_user_watches` | 1048576 | IDE/build file watching |
| `net.core.default_qdisc` + `tcp_congestion_control` | `fq` + `bbr` | Low-latency throughput (modules loaded via `/etc/modules-load.d/network-performance.conf`) |

## Network / power

- Wi-Fi power-save off (`/etc/NetworkManager/conf.d/wifi-powersave-off.conf`) — removes periodic latency spikes.
- USB Lightspeed receiver kept awake (`/etc/udev/rules.d/80-mouse-performance.rules`, `power/control=on`) — no polling-rate drops.
- Ethernet `eno1` present but unused/down; Wi-Fi is the active uplink.

## Package cleanup (all verified absent afterwards, `rpm -Va` clean)

Removed: `polkit-pkla-compat` (source of recurring login errors — gone after
reboot, 0 pkla errors in the new boot), `intel-lpmd`, `mcelog`,
`thermald`, `qemu-guest-agent`, `virtualbox-guest-additions`,
`open-vm-tools` (+desktop), `spice-vdagent`, and `anaconda-live`
(`--noautoremove` to preserve Cockpit/Zenity dependencies).

Also: 0 pending DNF/Flatpak updates at final check, no failed system/user
units, SELinux `Enforcing`, firewalld active, NTP synced, old coredumps
cleared, Btrfs scrub clean (no errors), NVMe SMART PASSED (≈36% endurance
used, 0 media errors). Benign log noise catalogued (irqbalance NVMe MSI-X
affinity denials — kernel-managed, HP ACPI/WMI firmware warnings, PipeWire
RAOP latency note, gsd-power backlight assertion).

## Development environment installed and verified

GCC/G++ 16.2, Clang 23.1, CMake 4.3, Meson 1.12, Ninja 1.13, Vala 0.56,
blueprint-compiler, full GTK4/libadwaita/graphene/gstreamer/wayland devel
stack, Rust/Cargo 1.100, Node 26/npm, OpenJDK 25, Python 3.15, GDB,
Valgrind, perf (koon COPR), strace, Docker/Kiri(k3s)/Podman. A Vala/GTK
project (FocusTimer) was meson-built successfully as a smoke test. Git
global identity
(`truongvantuan <truongvantuan@users.noreply.github.com>`,
`init.defaultBranch=main`, credential helper libsecret) and an Ed25519 SSH
key were configured; SSH push to GitHub is pending the user adding the
public key in GitHub Settings (HTTPS pushes via `gh` work meanwhile).

## Display / desktop notes

- 2560×1440 @ 144 Hz, VRR/variable refresh advertised and usable;
  GNOME `accel-profile flat`, speed 0.0 (libinput acceleration off —
  maccel at kernel level is the only curve).
- `localsearch-3` indexing was observed over `~/Github`/build dirs —
  exclusion/mask recommended if it ever causes I/O noise (not applied;
  observed harmless).
- Kiri k3s container runs on 127.0.0.1:6443 and consumes idle resources —
  stop it when not needed (noted, left running by user choice).
- Tooling suggestions given (not installed): `btop`, `restic` backups,
  VA-API check (`vainfo`), wired-Ethernet firewall-zone hardening.

## Post-reboot verification (final phase)

After the BORE switch the machine was rebooted and everything re-verified:
koon kernel default, BORE active with no sched_ext daemon, tuned profile
active, all sysctl values live, maccel loaded with the saved Linear profile
restored by udev, 0 failed units, 0 pending updates, temperatures normal
(CPU ~71 °C Tctl under desktop load, iGPU ~56 °C, NVMe ~52 °C).
