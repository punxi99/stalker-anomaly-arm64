# Performance of the b73 Mac client: measurements

Numbers below were taken on one machine (Apple M4 Pro, 12 cores, 16 GPU cores, 24 GiB, macOS 27.2.1,
3024×1964 @ 120 Hz), building `raylink-b73` from this repository, game data = clean Anomaly 1.5.3 +
the pinned RayLink-Coop overlay, no mods.

Method for every run: `--unattended` offscreen, fixed pixel count with `--size`, `--script` timeline,
`ANOMALY_STATE_ROOT` pointing at a copy of one save (`bench`, l01_escape) so the player's profile is
never touched. A scene is the Rookie village (`xr_harness.tp(-215,-7.5,-40.6,0)`, noon, clear weather)
with an AK-74 in slot 2. Frame statistics are the 10-second windows the shell writes to
`anomaly-shell.log`: fps, CPU time of a frame, GPU time per frame, draws, passes and the frame
interval histogram.

## Throughput and GPU load

| scene | size | fps | GPU ms/frame | GPU utilization (`ioreg`) |
|---|---|---|---|---|
| Cordon field | 1662×1080 | 113–119 | 5.7–6.2 | — |
| Cordon field | 3024×1670 | 109–111 | 6.0 | 70–80 % |
| Rookie village | 3024×1670 | 98–105 | 16.3–16.6 | 100 % |
| desktop, idle | — | — | — | 16–25 % |

The village is GPU-bound: CPU sits 3.1 ms per frame waiting for the GPU. The field leaves headroom
(CPU 9.0 ms, GPU 6.0 ms).

## Draw/reload of a weapon

Twelve seconds of idle, eight draw/holster presses 1.5 s apart, five reloads 2.5 s apart, then idle
again, in both the Cordon field and the village: fps stays inside the values above, worst single
frame 20–29 ms (one 71 ms spike on a reload). No systematic dip is reproducible this way; a capped
60 Hz interactive run is needed to judge what a player sees.

## Where a frame goes (Metal System Trace)

`xctrace record --template 'Metal System Trace'` of the village, 70 s; frames with 3–40 ms of GPU
time (8005 of 9805, the rest are loading, teleport and hitches), median GPU time per frame 17.6 ms.

| channel | ms/frame | share |
|---|---|---|
| Fragment | 14.14 | 80.2 % |
| Vertex | 2.38 | 13.5 % |
| Compute | 1.11 | 6.3 % |

40 GPU commands per frame (the engine's own counter says 32 passes plus blits and resolves).

| pass | ms/frame | share | calls/frame |
|---|---|---|---|
| phase_combine | 4.69 | 26.6 % | 11.95 |
| Perform_lighting | 2.30 | 13.0 % | 2.08 |
| DEFER_SUN | 2.07 | 11.8 % | 2.62 |
| SPOT_LIGHTS | 1.46 | 8.3 % | 1.04 |
| SHADOWED_LIGHTS_RENDER_SUBSPACE | 1.42 | 8.1 % | 1.46 |
| phase_bloom | 0.94 | 5.3 % | 5.74 |
| phase_pp | 0.75 | 4.3 % | 0.95 |
| DEFER_PART0_SPLIT | 0.64 | 3.6 % | 1.04 |
| combine_2 | 0.64 | 3.6 % | 0.95 |
| SE_SUN_NEAR_sub_phase | 0.60 | 3.4 % | 1.04 |
| DEFER_PART1_SPLIT | 0.45 | 2.5 % | 1.03 |
| DEFER_TEST_LIGHT_VIS | 0.39 | 2.2 % | 1.02 |
| render_distort_objects | 0.23 | 1.3 % | 0.96 |
| Forward_rendering | 0.15 | 0.8 % | 0.95 |

Grouped: lighting and shadows ≈ 8.2 ms (47 %), deferred combine 4.7 ms (27 %), post
(bloom, pp, combine_2, distortion) ≈ 2.6 ms (15 %). Two unlabelled encoders (`Render Command 24/26`)
add ≈ 0.9 ms.

Per-pass attribution needs the shim's encoder labels (`41a74965`): without them Metal System Trace
reports only unnamed commands. The trace itself costs about 2× the frame time, so read the shares,
not the absolute milliseconds.

## Settings, measured one at a time

Same scene, fps cap lifted (`--unlocked-graphics`, `gfx_fps unlimited`), GPU ms/frame over three
10-second windows:

| change | GPU ms/frame |
|---|---|
| baseline | 17.2 / 17.3 |
| `r__geometry_lod 0.6` | 15.6 / 15.6 / 15.6 |
| `r2_detail_bump off` | 15.8 / 15.7 / 15.7 |
| `r__detail_density 0.2`, `r__detail_radius 40` | 16.4 ×3 |
| `r2_sun_details off` | 16.4 / 16.2 / 16.6 |
| `r2_soft_particles off` | 16.6 / 16.2 / 16.3 |
| `smap1024` (console) | 16.8 / 16.9 / 16.9 — the knob is a command line flag, this run changed nothing |
| `r2_ls_bloom_fast on` | 24.5 / 26.6 / 26.8 — a regression of ~10 ms |

Run-to-run noise in this scene is ±0.5–1 ms (NPCs and weather animation), so only the first, the
second and the last rows are outside it. The shadow map size only moves with `-smap1024` on the
engine command line (`64`…`4096`), not with a console command.

## Reproducing

```bash
# 1. a state root with the save and the player's settings, shader cache shared
STATE=/tmp/anomaly-perf
mkdir -p "$STATE/Application Support/Anomaly/appdata/savedgames" "$STATE/Caches/Anomaly" "$STATE/Logs/Anomaly"
cp ~/Library/Application\ Support/Anomaly/appdata/savedgames/player\ -\ autosave.scop \
   "$STATE/Application Support/Anomaly/appdata/savedgames/bench.scop"
ln -sfn ~/Library/Caches/Anomaly/shaders "$STATE/Caches/Anomaly/shaders"

# 2. a timeline: load, skip the loading screens, go to the village, take an AK-74, idle
cat > /tmp/village.script <<'EOF'
# standalone
0.4 console gfx_fps unlimited
1 console start server(bench/single/alife/load) client(localhost)
2 waitlevel 300
1 key Left Shift
3 key Left Shift
6 key Left Shift
12 console run_string xr_harness.env(12,0,"w_clear1")
13 console run_string xr_harness.tp(-215,-7.5,-40.6,0)
14 console run_string xr_harness.weapon("wpn_ak74",2)
14.5 console run_string xr_harness.weapon("wpn_ak74",2)
16 log PHASE idle begin
48 log PHASE idle end
49 quit
EOF

# 3. run, then read the windows between the PHASE marks
ANOMALY_STATE_ROOT=$STATE build/raylink/RayLink.app/Contents/MacOS/anomaly \
    --data-root "$PWD/build/raylink/Anomaly" --script /tmp/village.script \
    --exit-after 80 -dbg --size 3024x1670 --unlocked-graphics
grep -a "fps (\|metal: gpu" "$STATE/Logs/Anomaly/anomaly-shell.log"
```

GPU utilization while it runs: `ioreg -r -d 1 -c IOAccelerator -w 0 | grep -o '"Device Utilization %"=[0-9]*'`.
Per-pass breakdown: record the same command under
`xctrace record --template 'Metal System Trace' --launch -- …` and export the
`metal-gpu-intervals` table.

## What this suggests

- The frame is fragment-bound: resolution, number of lights and post-processing are the levers,
  not geometry submission or the API layer.
- Cheap wins: geometry LOD, detail bump, `r2_ls_bloom_fast` kept off, fewer shadowed lights.
- Vertex work is 2.4 ms and CPU submission 9 ms, so a different graphics API (DX12, native Metal)
  cannot buy much; the community's DX12 backend for the same engine measured no gain over DX11.
