# MAME foreground release and save completion

The custom Unix MAME build handles SIGTERM by setting a `sig_atomic_t` flag.
Its main loop consumes that flag and calls `schedule_exit()`, including while
paused. The signal handler performs no I/O, allocation, Lua calls or cleanup.
NVRAM remains MAME's normal synchronous save, with its existing file format.

## Protocol

For each MAME launch, UnixProcessManager creates a private directory and nonce,
passed as `RETROFE_MAME_EXIT_DIR` and `RETROFE_MAME_EXIT_TOKEN`.

* MAME publishes `running` after installing native SIGTERM handling.
* After emulation stops, MAME mutes audio, saves configuration and publishes
  `ready` before saving NVRAM. Hard resets do not release the foreground.
* The Sway wrapper moves only that MAME PID's windows to a temporary saving
  workspace, returns to the menu, then publishes `foreground`.
* RetroFE validates the nonce and live process group before returning
  `WaitResult::ForegroundReleased`. A retained supervisor reaps the launcher and
  waits for the entire process group to disappear.

Markers contain protocol version, nonce, MAME PID and process group. The wrapper
publishes the acknowledgement only after successful workspace commands. Native
ready alone is insufficient. Stale, malformed, symlink and wrong-group markers
are rejected. Once the wrapper returned the menu, its final cleanup must not
change workspace again: another game may now be in the foreground.

The normal quit chord sends SIGTERM to the validated native MAME PID, leaving the
wrapper available to perform the handoff. ExitWatch is disabled in the Linux
plugin configuration and command-line plugin lists. The plugin/trigger fallback
remains available for older MAME builds; Windows process handling is unchanged.

## Lifetime and game identity

Launcher supplies the canonical selected ROM path as the save-session key. A
subsequent launch of that same ROM waits, pumping the supplied frame callback.
Different ROMs can launch while earlier saves finish. Each launch has its own
channel and PID-specific workspace, so exit requests and focus changes cannot
target another game. Completed supervisors are collected on subsequent launches
and all remaining saves are drained by RetroFE shutdown.

Background saving has a 120-second grace period, followed by bounded TERM/KILL
escalation with errors logged. A process group still present after escalation
continues blocking its own game. Session shutdown requests MAME exit before
stopping the frontend and allows time for its save supervisors to drain.

MAME configuration is saved before the foreground acknowledgement to finish
shared configuration writes before another game can start. Flash/NAND contents
are not moved to a worker or optimized by this change. Large NVRAM files and disk
traffic remain possible; background MAME also retains memory until it exits.

## Tests

`retrofe_mame_exit_handoff_tests` exercises actual UnixProcessManager launches:
normal handoff, SIGTERM quit, legacy completion, stale and unconfirmed markers,
destruction after transfer, callback pumping, reaping, same-game serialization,
different-game overlap, multiple save draining and bounded escalation.

The optional `--probe EXECUTABLE ARGUMENT_STRING CWD` mode runs a caller-provided
isolated session. `RETROFE_TEST_QUIT_COMBO=1` requests quit after two seconds.
Test executables are excluded from the deployable runtime.

Hardware/source reports and the native MAME patch are archived on the canonical
Linux PC under `Reports/mame-exit-handoff-20261025`. Tests there use real Wayland
GLES MAME with deliberately slowed writes, and the development Pi verifies the
actual RetroFE/Sway handoff. Written release USBs are not modified.
