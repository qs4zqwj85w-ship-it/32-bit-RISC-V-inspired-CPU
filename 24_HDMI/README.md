# HDMI / DVI-compatible video subsystem (earlier standalone design)

> **Scope:** this directory contains the earlier 720×480 test-pattern pipeline built for the CPU-only board design. It is **not** instantiated by the current integrated top level, `27_CPU_GPU/cpu_gpu_top.sv`. The integrated system uses the GPU's own display path instead: `fb_line` scan-out plus `vdp_video` at 640×480 timing, 320×240 bitmap content, a 25.2 MHz pixel clock, and a 126 MHz serialiser clock. See [architecture.md](../architecture.md) and [GPU_extension.md](../GPU_extension.md).
>
> These files are kept because they are still used by `19_CPU/cpu_fpga_top.sv` and the root `build.sh`, and because they record the first video bring-up.

## Output

- 720×480 active pixels; horizontal total 858 and vertical total 525.
- 27 MHz pixel clock, approximately 59.94 Hz frame rate.
- Three vertical RGB bars: red, green, and blue. This simple pattern was chosen to prove all three color channels are being driven.
- DVI-compatible TMDS video over the board's HDMI-shaped connector. No audio or HDMI InfoFrames are generated.

480-line video was chosen as a first target because, as I put it, **“I thought flappy bird with 480 be kinda sick.”** It was a practical starting resolution, not a final display target.

## Pipeline

1. `video_timing.sv` generates pixel coordinates, sync, and active-video timing.
2. `video_pattern.sv` generates the RGB bars and outputs black during blanking.
3. `video_core.sv` combines timing and pattern generation.
4. Three `tmds_encoder.sv` instances encode red, green, and blue into 10-bit TMDS symbols. The blue encoder also carries HSync/VSync control symbols during blanking.
5. `gowin_hdmi_pll.sv` generates a nominal 135 MHz clock (5× 27 MHz) for the three Gowin OSER10 serialisers in `serializer.sv`.
6. `differential_output.sv` drives the serialised data and pixel clock through Gowin TLVDS_OBUF primitives.

The board's 27 MHz clock drives pixel timing and TMDS encoding directly. This design uses its own HDMI PLL and leaves the CPU/SDRAM PLL untouched.

This directory also contains `video_pattern_teddy.sv`, an alternative character pattern, and `tmds_video_core.sv`, a wrapper used by the video testbenches. Neither is part of the integrated design.

## Tang Nano 20K pin mapping

The constraints use the DVI/TMDS differential pairs shown in Sipeed's [Tang Nano 20K schematic, revision 3921](https://dl.sipeed.com/fileList/TANG/Nano_20K/2_Schematic/Tang_Nano_20K_3921_Schematics.pdf):

| TMDS signal | P pin | N pin |
|---|---:|---:|
| Clock | 33 | 34 |
| Data 0 (blue) | 35 | 36 |
| Data 1 (green) | 37 | 38 |
| Data 2 (red) | 39 | 40 |

## Build and verification status

**This design was successfully built and programmed; physical output was never tested.** A `SKIP_FLASH=1 ./build.sh` run completed synthesis, place-and-route, and bitstream packing for the CPU-only top level, and a normal `./build.sh` run programmed `cpu.fs` with openFPGALoader (6 MHz JTAG link, SRAM loading at 100%, DONE).

A monitor was not available, so no claim is made that a display ever locked to the signal or that the expected bars were visible. Serialiser bit order and phase, PLL behaviour in hardware, differential output behaviour, and monitor compatibility all remained unverified. Build and programming success alone do not establish any of those properties.

The testbenches in this directory (`tb_video_timing.sv`, `tb_video_pattern.sv`, `tb_tmds_encoder.sv`, `tb_video_core.sv`, `tb_tmds_video_core.sv`, `tb_gowin_hdmi_pll.sv`) run with `run_sim.sh`.

## Source references

- [Sipeed Tang Nano 20K board wiki](https://wiki.sipeed.com/hardware/en/tang/tang-nano-20k/nano-20k.html)
- [Sipeed Tang Nano 20K schematic, revision 3921](https://dl.sipeed.com/fileList/TANG/Nano_20K/2_Schematic/Tang_Nano_20K_3921_Schematics.pdf)
- [Sipeed Tang Nano 20K examples](https://github.com/sipeed/TangNano-20K-example)
- [Gowin FPGA documentation and resources](https://www.gowinsemi.com/en/support/home/)
