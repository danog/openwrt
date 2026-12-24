# Zyxel EX5601-T0 phone port (FXS) on OpenWrt — work in progress

**Status: experimental, not working yet.** The SLIC answers on SPI, but its PLL does not report
lock with the PCM clock the MT7986 currently generates, so the ProSLIC API's init refuses to start
and the line is never powered. See "Open problems".

## Hardware (verified on a running 25.12.7 router)

- SLIC: Silicon Labs/Skyworks **Si32282 rev 3** (ID register 0x00 = `0xcb`, ENHANCE 47 bit 7 = 0),
  dual FXS, PCM interface, no DTMF decoder (DTMF must be detected in software). Both channels
  answer; the board wires channel 0 (one RJ11).
- SPI: `spi@1100b000` (SPI1, pins 29–32, group `spi1_2`), CS0. OpenWrt's DTS already has a
  `proslic_spi@0` node (`silabs,proslic_spi`, mode 3, 10 MHz max, `reset-gpios = <&pio 25 0>`).
  Bind spidev at runtime:
  `echo spidev > /sys/bus/spi/devices/spi1.0/driver_override; echo spi1.0 > /sys/bus/spi/drivers/spidev/bind`
  Framing (MediaTek's GPL `proslic_sys_spi.c`, 8-bit words, 4 MHz): register read = one CS cycle
  `[0x60|chan, reg]` then read 2 bytes (value = first); write = `[0x20|chan, reg, val, val]`;
  chan 0 = `0x00`, chan 1 = `0x10`.
- Reset: GPIO 25 (gpiochip base 512 → `gpio537`), RSTB is active low: drive 0 = reset, 1 = run.
- PCM: MT7986 AFE ETDM5 on pins 62–65 (`PCM_DTX/DRX/CLK/FS`). OpenWrt's DTS leaves them
  unmuxed: `echo "pcm audio" > /sys/kernel/debug/pinctrl/1001f000.pinctrl-pinctrl_moore/pinmux-select`
  (a DTS fix would add `pinctrl-0 = <&pcm_pins>` with function `audio`, group `pcm` to `&afe`).
  **The SLIC does not answer on SPI at all without PCLK/FSYNC running.**
- FXS LEDs: GPIO 16 (green), 17 (amber), active high (Zyxel DTS).

## Packages in this branch

- `kmod-sound-soc-mt7986-slic` (`package/kernel/mt7986-slic-card`): ALSA card `mt7986-slic`
  (DL1/UL1 → ETDM, dummy codec, MT7986 clock master), playback `hw:0,0`, capture `hw:0,1`,
  8 kHz S16 mono. After loading, enable the AFE routes:
  `amixer -c0 cset name='O124 I032_Switch' on` (and `O125 I033`, `O018 I150`, `O019 I151`).
  Mainline's ETDM caps the frame at 2 slots (256 kHz BCLK, below the Si3228x minimum of 512 kHz,
  datasheet §5.2), so the module raises the ETDM slot count in `prepare` (`slots=`, default 8 =
  1.024 MHz like Zyxel), with `dai_format=` (4 DSP_A default, 5 DSP_B) and `bclk_inv=` (default 1).
- `slicreg` (`package/utils/slicreg`): `slicreg r CH REG`, `w CH REG VAL`, `dump CH FROM TO`.
- `fxsd` (`package/utils/fxsd`): userspace daemon running the Silicon Labs ProSLIC API over
  spidev, mirroring Zyxel's `ProSLIC_HWInit` (patch 040 of their GPL release) with Zyxel's LCCB
  constants. **The API is proprietary and not included**: build with `PROSLIC_API_DIR=...`.
  It keeps the PCM clock running, then resets and initialises the SLIC, sets forward active, polls
  hook state, and takes `ring on|off`, `tone dial|busy|off`, `linefeed open|fwd`, `status`
  (stdin or `/var/run/fxsd.sock`). `--check` reads only; `--init-only`; `--trace FILE` logs every
  SPI transaction (to later replay init without the API). **Never run with a wrong DC-DC config:**
  the converter generates ~−50 V (more when ringing); only Zyxel's shipped Si3228x LCCB constants
  match this board.

## Open problems

1. **PLL lock.** The API requires MSTRSTAT (reg 3) == `0x1F` after writing `0xFF` to it. Measured:
   no PCLK `0xf4`; 256 kHz (2 slots) `0x5d`; 512 kHz (S32) `0xd5`; 1.024 MHz, DSP_A, inverted
   BCLK (Zyxel's settings) `0xd1`; 4/16 slots `0xd5`. Bits 6/7 stay set and bit 1 clear. Candidates:
   FSYNC pulse shape/position from mainline ETDM, PCM pin drive/pull settings, or clock details of
   Zyxel's kernel (their patch 043 keeps ETDM enabled permanently). A logic analyser on pins 62–65
   would settle it.
2. **Stability.** Once, reloading the card module and then pulsing the SLIC reset while a
   1.024 MHz stream ran locked the router up (watchdog/panic reboot, no pstore log). Likely an AFE
   interrupt/DMA issue with the slot override; not reproduced or analysed.
3. Software DTMF (Si32282 has none), call control (baresip), persistent boot setup (pinmux,
   spidev, reset) are not done.

## Licensing

Everything in this branch is GPL. The Silicon Labs ProSLIC API (in Zyxel's GPL release only as
the deleted files of their patch 040, marked "Silicon Labs proprietary, no dissemination") must
not be added here; nor may binaries built with it be distributed.
