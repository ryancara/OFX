# Validation and performance

The numerical suite exercises the seven input spaces, reference Y coefficients, independent unit-sum checks for each RGB-to-XYZ Y row, published transfer vectors and both sides of each toe breakpoint. It checks signed and extended-range RGB, exposure equivariance over ±6 stops, all six metering combinations, area and alpha weights, trim boundaries, black and near-black zones, non-finites, overflow, byte identity and deterministic sampling. The simulated host loads the compiled bundle binary and exercises the OFX ABI, full-frame ROI and Source fetch, partial output, signed padded strides in both directions, negative and nonzero origins, and PAR 1.33 at widths 1920 and 3840. It also covers odd source dimensions at half scale, external black and bright buffer margins, incomplete Source coverage, missing Source from ROI through render, image errors, instance isolation, cancellation, parameter snapshots, render determinism, image releases and host-cooperative output. Straight and premultiplied alpha renders exercise linear Rec.709 and DaVinci Intermediate, with independent metering and output expectations, zero-alpha handling and bit-exact alpha preservation.

Focused tests were also run against the reviewed commit `79ff1308bd0b82eba38ec2e80f874a3c30d6eba5`. Each PAR and proxy fixture failed to render. On the oversized buffer fixture, the old code returned 0.135 with a black margin and 0.00390625 with a bright margin for a pixel that should be 0.045. Host-provided 100% trim values on both sides produced 0.102857 for a pixel that should be 0.18. The old ROI action also failed the disconnected-clip case. These fixtures pass on the corrected implementation. Both local Linux suites also passed with combined AddressSanitizer and UndefinedBehaviorSanitizer, and separately with ThreadSanitizer, including concurrent instances and the host worker path. Leak detection was disabled for the address-sanitized run in the cloud sandbox.

## Sampling and preview evaluation

Thirteen deterministic fixtures at 772 × 516 cover flat grey, high- and low-key scenes, concert and nightclub lighting, small highlights, saturated colours, fine stripes, black and near-black surrounds, letterboxing, a centred backlit subject and a bright peripheral subject. Each metric includes both linear Rec.709 and DaVinci Intermediate, both means and all three strategies (156 observations). Absolute differences in bounded automatic EV use a 12 EV maximum so the stress cases are visible. Tests print each observation that exceeds 0.10 EV in any comparison. View the individual cases with `ctest --test-dir build -V -R auto_exposure_numerical`.

| Comparison against sampled source at export resolution | P95 absolute EV difference | Maximum |
|---|---:|---:|
| Same-resolution, every pixel integrated into the same zones | 0.112 | 0.183 |
| Quarter-width and quarter-height preview, scene-linear area resize | 0.183 | 0.356 |
| Same preview size, encoded-domain bilinear without antialiasing | 5.255 | 5.341 |

The preliminary 0.10 EV P95 preview target was missed on both paths. These are synthetic stress fixtures. The bilinear model is a representative simple preview resizer and has no measured correspondence to Resolve's filtering.

- **Fine stripes**. Same-resolution geometric uniform and centre estimates differ by 0.165–0.183 EV. Variable sampled stripe occupancy adds variance to zone means, which biases their geometric average. Linear area resize retains the stripe energy and exposes the same effect. Bilinear preview entirely misses the bright stripe phase, causing 5.165–5.341 EV deviations across all six strategies in both encodings.
- **Black surround**. Same-resolution geometric uniform and centre differ by 0.112 and 0.100 EV respectively. Sparse positive pixels at the edge determine which zones cross zero. Area preview changes zone placement and admits more mixed edge zones, with 0.122–0.356 EV deviations across all six strategies. Bilinear deviations above 0.10 EV cover all three geometric strategies in both encodings and arithmetic uniform and trim in DI. Bilinear edge coverage and encoded-value interpolation both affect zone eligibility and luminance.
- **Nightclub**. DI bilinear differs by 0.118–0.347 EV across the six strategies. Narrow saturated bars are phase-sensitive, and code-value interpolation darkens sharp contrasts relative to averaging light. Linear-light area resize in DI still differs by 0.101 EV for arithmetic trim, 0.107 EV for geometric centre and 0.139 EV for geometric trim. Chromatic averaging and different zone placement redistribute the variable bar occupancy before geometric averaging or percentile ordering.
- **Small highlight**. Gaussian centre weighting raises the influence of the few bright pixels. Arithmetic centre differs by 0.138 EV against full-resolution integration and 0.146 EV on the area preview. Bilinear changes arithmetic centre by 0.199 EV in linear, and arithmetic uniform and centre by 0.288 and 0.638 EV in DI. The point highlight occupies only a few pixels. Interpolating between its code value and its background disproportionately reduces its contribution after decode.
- **Letterbox**. Bilinear geometric uniform differs by 0.105 EV in both encodings. A change in zone placement at the hard bar edge creates different mixed-luminance zones.

At the Gaussian's 50% default, centre weighting raises automatic EV by 0.603 EV with the arithmetic mean and 0.976 EV with the geometric mean for the centred backlit subject. The bright peripheral subject has less effect on the centre meter, which raises the automatic EV by 0.161 and 0.072 respectively. Claude independently reproduced all three P95 values. The stronger Gaussian weighting raises linear-area preview P95 from 0.167 EV to 0.183 EV. The additional scenes leave the measured P95 values unchanged. The encoded-bilinear P95 remains dominated by stripe aliasing.

On the same fixtures, linear-area preview P95 was 0.183 EV with the current grid, 0.161 EV with Claude's normalised-lattice alternative and 0.093 EV with Codex's cell-centre alternative. In the four-pixel straight-alpha example, the current grid combines positive and negative samples within one zone for a metered luminance of 0.167. The cell-centre alternative splits those samples into separate zones and meters 0.500. This difference follows from where each estimator applies zone eligibility. The existing partition is retained because the alternatives change dimensions below 256 pixels, and there is currently no evidence of a material impact in the intended Resolve workflow.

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

Output application dominates DI processing. The above results are from the initial implementation benchmark. The review changes leave the double-precision output path and analytical transfer functions intact. The linear path uses direct multiplication, while the nonlinear paths dispatch once per operation to preserve readable analytical transforms. The adapter can hand independent output bands to the host's existing OFX thread suite. Analysis remains single-threaded and bounded in sample count. Keeping the direct C API, shared estimator and analytical transfer paths avoids separate scheduling, estimator and approximation code.

### Linear precision experiment

An isolated prototype rounded the gain to float32 and used float32 products for linear RGB, with the existing validity checks and the same build options. There was no consistent speedup. The table gives the range of two median output times per implementation, measured in alternating single-vCPU Release runs on the same Xeon guest using the same benchmark pattern.

| Raster | Double gain and products | Float gain and products |
|---|---:|---:|
| 3840 × 2160 | 35–61 ms | 39–43 ms |
| 6000 × 4000 | 106–111 ms | 105–111 ms |
| 8256 × 5504 | 233–252 ms | 229–240 ms |
| 10000 × 6000 | 309–339 ms | 314–391 ms |

For a gain just above 2 and a channel at half the float32 maximum, the mathematical product is approximately one quarter of a float32 step above `FLT_MAX`. Ordinary round-to-nearest yields `FLT_MAX`. The current policy compares the double-precision product with the float32 limit before rounding and preserves the entire pixel when the product is outside that limit. The regression checks this policy distinction. The double-precision path remains in use given the inconsistent benchmark impact and satisfactory initial owner testing. The suite also checks both signs at the float32 limit, signed zero, subnormal underflow, non-finite input, alpha payloads and zero-EV byte identity.

## Real host validation pending

Initial owner testing in Resolve confirmed loading, operation and satisfactory responsiveness. Recheck the corrected binary with non-square pixels, reduced-resolution previews, the revised metering controls and representative photographs. The upstream render trace can establish whether downstream-only grading changes invoke this effect. Validate RawNode and confirm which hosts honour dynamic UI enablement and the optional thread suite. The macOS 15.0 Mach-O deployment target is a packaging setting. The independent re-review confirmed that the earlier defects were resolved. Final verification of the cleanup and explicit owner approval remain pending.
