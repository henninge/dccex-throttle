# CLAUDE.md

Firmware for a self-built DCC-EX model-train throttle. It is a Zephyr RTOS application (Zephyr 4.3, tree at `~/workspace/zephyr`) for the Raspberry Pi Pico 2 W (`rpi_pico2/rp2350a/m33/w`). It connects over WiFi to a DCC-EX command station's access point and drives locomotive address 3 through the DCC-EX text protocol over TCP port 2560.

This is the author's first Zephyr project. When you change code, explain the Zephyr idioms involved (devicetree, Kconfig, SYS_INIT, threads, msgq).

## Build / flash / console

Tasks are defined in `Taskfile.yaml` (go-task):

- `task build`: writes `git-commit.conf`, then runs `west build -p auto -b rpi_pico2/rp2350a/m33/w --extra-conf local.conf --extra-conf git-commit.conf . -- -DUSER_CACHE_DIR=<project>/.cache/zephyr`. The `west` commands prepend `~/workspace/.venv/bin` to `PATH` themselves, so the venv doesn't need to be activated.
- `task build-always`: the same build with a pristine build directory.
- `task flash`: `west flash -r uf2`. Only run it when the user asks, because a Pico has to be attached.
- `task console`: opens minicom on `/dev/ttyACM0` at 115200 baud.

`local.conf` is gitignored and holds `CONFIG_WIFI_SSID` / `CONFIG_WIFI_PASSWORD`, which are secrets. Never print it or commit it. A build without it lacks the WiFi credentials.

There are no unit tests. To verify a change, build it with `task build`; behaviour can only be checked on real hardware.

## Hardware (see `boards/rpi_pico2_rp2350a_m33_w.overlay`)

- Potentiometer on the throttle lever, read on ADC channel 0 through `zephyr,user` `io-channels`. It is wired backwards, so a high raw value means low speed. The usable raw range is narrow (`CONFIG_POTI_MIN` 2600 to `CONFIG_POTI_MAX` 2830).
- Control buttons (active low, pull-up): forward GP10, backward GP8, stop GP12.
- Function buttons GP14–GP19, aliased as white-left, white-right, yellow, black, green and blue. Their DCC function behaviour is **not implemented yet**: the handlers only log.
- LEDs (active high): forward GP11, backward GP9, stop GP13. The RGB status LED is blue GP20, green GP21, red GP22.
- Status LED stages: red = booting, green = WiFi up, blue = connected to DCC-EX.

## Architecture (`src/`)

Boot happens in `SYS_INIT(..., APPLICATION, prio)` hooks, in priority order from `thread_prios.h`. Several of these hooks block until they succeed:
`banner` (95) → `console` (96, only with the `usb_acm_serial` shield; blocks until a terminal sets DTR) → `buttons`, `leds` (97) → `wifi_connect` (98, blocks until DHCP) → `dcc_connect` (99, blocks until TCP connects).
Zephyr starts the static threads (`K_THREAD_DEFINE`) only after all APPLICATION init hooks have run.

Data flow:

```
buttons (GPIO ISR) ─┐
                    ├─► ctrl_queue (queue.c, struct message) ─► state thread (state.c)
poti thread (ADC) ──┘                                               │ state machine
                                                                    ▼
                                         state_changed msgq (Velocity) ─► dcc send thread (dcc.c) ─► TCP ─► DCC-EX
                                                                                                     ▲
                                                          dcc recv thread ◄──────────────────────────┘ (logs only)
```

- `queue.c/h`: `ctrl_queue` holds input events (`MSG_SPEED`, `MSG_DIRECTION`, `MSG_STOP`, `MSG_FUNC_ON/OFF`). STOP is put at the front of the queue. When the queue is full it is purged.
- `state.c/h`: the state thread. It has two states, `driving` and `stopped`. While driving, every lever speed change and direction change is published at once on the `state_changed` msgq as a `Velocity` (a reverse while moving switches immediately; the decoder's momentum smooths it). STOP latches `stopped` and publishes `stop = true`. While stopped, lever moves are only remembered. A direction button releases the stop and the loco takes the current lever speed. The thread boots into `stopped`, so the loco never starts on its own at power-on.
- `dcc.c`: the send thread turns a `Velocity` into `<t 3 speed dir>`, or into `<!>` for an emergency stop, which stops every loco on the layout. It sends `<#>` as a keep-alive after about 60 s of idle time and `<F 3 0 1>` (F0 on) at startup. The recv thread parses `<l 3 0 speedbyte flags>` but does not use the result yet.
- `poti.c`: a cooperative-priority thread that polls the ADC every `CONFIG_POTI_POLL_MSEC` ms. It averages `CONFIG_POTI_SAMPLES` samples and maps the result to a speed from 0 to `SPEED_MAX` (126; DCC-EX rejects 127 with `<X>`). A zone of `CONFIG_POTI_DEADZONE` counts at each end always counts as speed 0 or full speed. A new speed is only sent when the raw value has moved by at least `CONFIG_POTI_HYSTERESIS` counts, except that speed 0 and full speed are always sent.
- `leds.c/h`: the direction and stop LEDs, plus the RGB status stages.
- `wifi_connect.c`: WPA-PSK connect and DHCP wait. It is only compiled when `CONFIG_WIFI=y`.
- `banner.c`: prints `CONFIG_GIT_COMMIT` at boot.

App-specific Kconfig symbols live in `Kconfig`. General config is in `prj.conf`, and the board-specific config is in `boards/*.conf`.

`boards/shields/usb_acm_serial` is a USB-CDC console shield. It has to be symlinked into `zephyr/boards/shields` and enabled with `--shield usb_acm_serial`. The default `task build` does not use it.

## DCC-EX protocol notes

- `<t CAB SPEED DIR>`: throttle command. DIR is 1 for forward and 0 for reverse.
- `<!>`: emergency stop for all locos.
- `<F CAB FUNC 0|1>`: switches a function off or on.
- `<#>`: ping.
- `<l CAB REG SPEEDBYTE FUNCTMAP>`: loco state broadcast. In SPEEDBYTE, bit 7 is the direction (forward); a low part of 0 means stop, 1 means emergency stop, and n means speed n-1.
- Reference: https://dcc-ex.com/reference/software/command-summary-consolidated.html

## Conventions

- C with tab indentation. Helpers are `static`. Each module calls `LOG_MODULE_REGISTER(NAME)`.
- Thread priorities and SYS_INIT priorities are centralised in `src/thread_prios.h`.
- Commit messages follow the `feat:` / `fix:` prefix style.
