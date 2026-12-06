# Validation and performance

The numerical suite exercises the seven input spaces, published transfer vectors and both sides of each toe breakpoint. It checks signed and extended-range RGB, exposure equivariance over ±6 stops, all six metering combinations, area and alpha weights, trim boundaries, black and near-black zones, non-finites, overflow, byte identity and deterministic sampling. The simulated host loads the compiled bundle binary and exercises the OFX ABI, full-frame ROI and Source fetch, partial output, signed padded strides in both directions, nonzero origins, render scale and PAR, image errors, instance isolation, cancellation, parameter snapshots, render determinism, image releases and host-cooperative output.

## Sampling and preview evaluation

Twelve deterministic fixtures at 772 × 516 cover flat grey, high- and low-key scenes, concert and nightclub lighting, small highlights, saturated colours, fine stripes, black and near-black surrounds, letterboxing and backlight. Each metric includes both linear Rec.709 and DaVinci Intermediate, both means and all three strategies (144 observations). Absolute differences in bounded automatic EV use a 12 EV maximum so the stress cases are visible. Tests print each observation that exceeds 0.10 EV in any comparison. View the individual cases with `ctest --test-dir build -V -R auto_exposure_numerical`.

| Comparison against sampled source at export resolution | P95 absolute EV difference | Maximum |
|---|---:|---:|
| Same-resolution, every pixel integrated into the same zones | 0.111 | 0.167 |
| Quarter-width and quarter-height preview, scene-linear area resize | 0.167 | 0.356 |
| Same preview size, encoded-domain bilinear without antialiasing | 5.255 | 5.341 |

The preliminary 0.10 EV P95 preview target was missed on both paths. These are synthetic stress fixtures. The bilinear model is a representative simple preview resizer and has no measured correspondence to Resolve's filtering.

- **Fine stripes**. Same-resolution geometric uniform and centre estimates differ by 0.165–0.167 EV. Variable sampled stripe occupancy adds variance to zone means, which biases their geometric average. Linear area resize retains the stripe energy and exposes the same effect. Bilinear preview entirely misses the bright stripe phase, causing 5.182–5.341 EV deviations across all six strategies in both encodings.
- **Black surround**. Same-resolution geometric uniform and centre differ by 0.111–0.112 EV. Sparse positive pixels at the edge determine which zones cross zero. Area preview changes zone placement and admits more mixed edge zones, with 0.132–0.356 EV deviations across all six strategies. Bilinear deviations above 0.10 EV cover all three geometric strategies in both encodings and all three arithmetic strategies in DI. Bilinear edge coverage and encoded-value interpolation both affect zone eligibility and luminance.
- **Nightclub**. DI bilinear differs by 0.157–0.347 EV across the six strategies. Narrow saturated bars are phase-sensitive, and code-value interpolation darkens sharp contrasts relative to averaging light. Linear-light area resize in DI still differs by 0.101 EV for arithmetic trim and geometric centre, and 0.139 EV for geometric trim. Chromatic averaging and different zone placement redistribute the variable bar occupancy before geometric averaging or percentile ordering.
- **Small highlight**. Bilinear changes arithmetic centre by 0.106 EV in linear, and arithmetic uniform and centre by 0.288 and 0.335 EV in DI. The point highlight occupies only a few pixels. Interpolating between its code value and its background disproportionately reduces its contribution after decode.
- **Letterbox**. Bilinear geometric uniform differs by 0.105 EV in both encodings. A change in zone placement at the hard bar edge creates different mixed-luminance zones.

Photographic validation should establish how often these patterns occur at actual working previews. The transform's colour fidelity and the sampling comparison are tested separately from any host's resize and cache policy.

## CPU benchmark

Run the opt-in Release benchmark with:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAUTO_EXPOSURE_BENCHMARK=ON
cmake --build build --parallel
build/plugins/AutoExposure/auto_exposure_benchmark
```

The benchmark times only metering plus EV derivation and output application, separately. It uses one warm-up and a median of three timed iterations, preallocated buffers, opaque RGBA, arithmetic uniform metering and a deterministic repeated RGB pattern. It runs on one thread to isolate the numerical core. Timings exclude allocation, host negotiation, host worker startup, image transfers and any application cache effects. The benchmark machine was a Linux x86_64 Cloud guest with an Intel Xeon Platinum 8573C, three visible vCPUs and a two-CPU cgroup quota. The compiler was GCC 14.2 in Release mode. The simulated host test checks parallel output with two active workers. These timings cannot establish Apple Silicon or Resolve throughput.

| Raster | Linear analysis | Linear output | DI analysis | DI output |
|---|---:|---:|---:|---:|
| 3840 × 2160 | 2.56 ms | 42.63 ms | 8.80 ms | 380.40 ms |
| 6000 × 4000 | 3.38 ms | 126.11 ms | 16.46 ms | 1,075.41 ms |
| 8256 × 5504 | 4.58 ms | 247.52 ms | 24.31 ms | 2,063.47 ms |
| 10000 × 6000 | 5.02 ms | 320.46 ms | 20.47 ms | 2,741.88 ms |

Output application dominates DI processing. The linear path uses direct multiplication, while the nonlinear paths dispatch once per operation to preserve readable analytical transforms. The adapter can hand independent output bands to the host's existing OFX thread suite. Analysis remains single-threaded and bounded in sample count. Keeping the direct C API, shared estimator and analytical transfer paths avoids separate scheduling, estimator and approximation code.

## Real host validation pending

Verify float RGBA negotiation, Sources and preview scales delivered by Resolve and RawNode, the edge cases above with representative photographs, whether downstream-only changes invoke upstream renders, and interaction latency on the intended hardware. Confirm which hosts honour dynamic UI enablement and the optional thread suite. No host-specific caching behaviour has been established. Independent Claude review and owner testing are pending.
