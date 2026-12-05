# 27_CPU_GPU software

Standalone software for the integrated RV32IM CPU and command-driven 2D GPU.
These applications live separately from the earlier baseline under
`27_CPU_GPU/software/` so they can be built, loaded, and iterated on without
replacing that software.

## Applications

- `isoshooter/` — **ISO SIEGE**, an isometric action game with a fixed-tick
  update loop, keyboard/controller input, and a GPU-command renderer.
- `wolf3d/` — a Wolfenstein 3D-inspired ray-casting game.
- `gpu_demo/`, `tri_demo/`, `tri_anim/` — graphics demonstrations.
- `uart_hello/` — UART startup example.
- `tests/` — standalone CPU/GPU validation images and build instructions.

Each game directory includes a `build.sh`. From the repository root:

```bash
bash 27_CPU_GPU/software_claude/isoshooter/build.sh
bash 27_CPU_GPU/software_claude/wolf3d/build.sh
```

The build scripts create `.hex` images for the UART program loader. Follow the
game's source comments and the hardware tools' instructions to load an image.
For PC-side gameplay/testing, see each game's `host/` directory and test script.
GPU validation build and hardware-test guidance is in `tests/README.md`.

## Game update: ISO SIEGE

ISO SIEGE is a separate isometric action game developed for the integrated
CPU/GPU. Its renderer uses a Wolfenstein 3D-like grid-world approach: world
positions are projected into screen space, and walls, crates, and actors are
drawn in depth order. It is not a Wolfenstein 3D port and does not use the
first-person ray-casting renderer.

The update focused on making play feel smooth while respecting the limited
CPU/GPU interface. The main loop drains queued input, advances the game by the
elapsed fixed-rate ticks, renders a frame, waits for vertical blank, swaps the
framebuffer, and waits for GPU work to finish. The renderer issues compact
2D-GPU drawing commands for the isometric floor, occluding blocks, actors,
effects, and HUD rather than drawing pixels individually in software.

Implementation was produced collaboratively by multiple AI coding agents,
including Opus and Luna, under human direction. Builds and host-side checks
provide development feedback; smooth operation and frame rate should be
confirmed on the target board before making measured performance claims.