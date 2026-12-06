# Processing contract

Auto Exposure uses the OpenFX C API directly. The numerical core receives a read-only byte-strided RGBA source view and a writable destination view. Each instance stores only its clip and parameter handles. Parameters are read at render time into a local snapshot, and each render owns its metering data. The effect requests the complete canonical Source region in ROI negotiation and when it fetches the image. The fetched image's integer pixel RoD defines required coverage and the valid metering and processing extent. The host supplies this rectangle at the active render scale and pixel aspect ratio. The adapter verifies that the addressable bounds cover the RoD, then offsets the Source pointer to the RoD origin using the original signed row stride. Absolute raster coordinates address Source and Output, with a shared clip PAR through OFX's default clip preferences.

The effect disables tiling at the effect and clip levels and disables host same-frame subdivision. The result is written only inside the render window. Missing Source imagery (`clipGetImage` returning `kOfxStatFailed`) or pixels outside the supplied Source bounds produce transparent black. An unconnected Source or an unavailable canonical RoD leaves ROI negotiation at the host default. During render, if the canonical RoD is unavailable, the default fetch region is used and the returned pixel RoD still defines required coverage. An incomplete Source buffer, an unavailable Output or an Output that cannot cover the window causes render failure. Other suite errors propagate. Acquired image handles are released on exit. The host abort flag is checked before processing, per metering zone row and per output row or 4,096-pixel span. The output step may use synchronous OFX worker threads over disjoint row bands, with at least 256 Ki pixels per requested worker. It also works serially where the host supplies a single thread, omits the suite or declines a launch. Each worker checks for abort. The plugin assembles no persistent analysis cache.

## Colour, alpha and exceptional values

The selected RGB-to-XYZ Y row defines native linear luminance. DaVinci Intermediate and ACEScct decode before applying the Y row or gain and re-encode after gain. ACEScct uses AP1 throughout. Its logarithmic inverse continues past the half-float limit for float32 processing. The linear spaces use direct multiplication on output. The result preserves extended range and negative values within the representable range of the selected encoding. RGB ratios are preserved in scene-linear light, subject to float32 quantisation, underflow and the exceptional-pixel policy. Exactly zero total EV takes a byte-copy path that bypasses the transfer functions.

- Opaque input uses full metering weight and ignores the alpha value for RGB. Straight and premultiplied input use finite positive alpha as coverage, capped at one for metering. Alpha is copied bit-for-bit.
- Premultiplied nonlinear input is divided by the stored alpha before decoding and multiplied by that alpha after re-encoding. A nonpositive or non-finite alpha leaves its encoded RGB bytes unchanged because straight RGB cannot be recovered. Premultiplied linear RGB can be scaled directly, including emission at zero alpha.
- Metering ignores invalid RGB, invalid coverage and non-finite decoded luminance. To keep double accumulation bounded, it also excludes luminance magnitudes exceeding `DBL_MAX / (2 × rasterArea)`.
- Output preserves the RGB of a pixel when any input RGB channel is non-finite or a computed RGB channel is non-finite or outside float32 range. Finite underflow rounds in float32. The plugin applies exposure only, without clipping, tone mapping or gamut compression.

## Sampling and metering

For a raster axis of length `D`, the sampling grid has `N = min(D, 256)` cells. Cell `i` spans integer coordinates from `floor(i × D / N)` to `floor((i + 1) × D / N)` exclusive, relative to the raster origin. A fixed integer mix of the two-dimensional cell index selects one pixel per cell on each axis. This keeps sampling deterministic and varies the sample phase in both directions. When the axis is 256 pixels or smaller each cell is one pixel wide. The number of samples is at most 65,536.

Consecutive groups of up to four cells on each axis form `ceil(Nx / 4) × ceil(Ny / 4)` zones. A sample's mass is its cell area times its valid alpha coverage. Each zone is the signed arithmetic mean of its valid samples by that mass. A zone is eligible for either mean only when its mean Y is finite and strictly positive. Invalid samples contribute zero mass. An exactly black zone is excluded, while an arbitrarily dark positive zone can retain its area and influence the result. Both may contribute to the signed average within a mixed zone. An empty eligible distribution produces zero automatic EV.

Arithmetic metering is the weighted mean of zone Y. Geometric metering is `exp2(weightedMean(log2(zoneY)))`. The strategies change only zone weights.

- **Uniform** uses each eligible zone's represented mass.
- **Centre weighted** multiplies the mass by `exp(−4 × centre × (u² + v²))`, where `u` and `v` are the zone's geometric centre in the full pixel RoD, with each axis mapped to `[-1, 1]`. At 50% the Gaussian standard deviation is one quarter of each frame dimension. The weighting scales with the frame, including at non-square PAR. Zero centre weighting reproduces uniform exactly.
- **Percentile trimmed** sorts eligible zones by Y and keeps the portion of their cumulative mass between `shadowExclusion` and `1 − highlightExclusion`. Boundary zones contribute their retained fractional mass. Each exclusion is limited to 45%, so at least 10% of eligible mass remains. Zero exclusions reproduce uniform exactly.

## Controls

| Name | Stable ID | Values and provisional default |
|---|---|---|
| Input Colour Space | `inputColourSpace` | Fixed order below. Default index 0 |
| Averaging Method | `averagingMethod` | **Arithmetic**, Geometric |
| Metering Strategy | `meteringStrategy` | **Uniform**, Centre Weighted, Percentile Trimmed. Instance-wide selection |
| Centre Weighting | `centreWeighting` | 0–100%, default 50%. Centre Weighted only |
| Shadow Exclusion | `shadowExclusion` | 0–45% of eligible mass, default 5%. Percentile Trimmed only |
| Highlight Exclusion | `highlightExclusion` | 0–45% of eligible mass, default 5%. Percentile Trimmed only |
| Exposure Compensation | `compensationEV` | −12 to +12 EV, default 0. Added after automatic strength |
| Automatic Strength | `autoStrength` | 0–100%, default 100%. Multiplies the bounded automatic correction |
| Maximum Automatic Correction | `maxAutoEV` | 0–12 EV, default 4. Symmetric clamp on raw automatic EV |

Colour choices in stored index order are DaVinci Wide Gamut / DaVinci Intermediate, DaVinci Wide Gamut Linear, ACES AP0 Linear (ACES2065-1), ACES AP1 Linear (ACEScg), ACEScct, Linear Rec.2020 and Linear Rec.709. The host can disable strategy-specific controls. Their values are read only for the relevant strategy. Out-of-range choices select index zero, finite out-of-range slider values clamp, and non-finite slider values use the defaults. The numerical core independently enforces the same limits and defaults on normalised percentile exclusions.

For an eligible metered value `Y`, raw automatic EV is `log2(0.18) − log2(Y)`. The plugin clamps it by the maximum automatic correction, multiplies by automatic strength and adds compensation. Gain is `exp2(totalEV)`. Setting strength or maximum correction to zero leaves manual compensation active and skips sampling. The target grey is fixed at 0.18.

## Provenance and dependencies

The metering code independently implements weighted means, deterministic stratification and partial-mass percentile trimming. The implementation uses the Stage 2 scope and published specifications. OfxRawHost and Spektrafilm source were neither consulted nor reused for implementation. The Stage 1 investigation and reconciliation were unavailable in the task workspace.

- The OpenFX C headers come from OpenFX 1.5.1 at commit `ab779510b2655b4d11a7e01e5c521f9aa8c88976`. CMake verifies the download hash. SDK notices remain in the headers and the SDK BSD-3-Clause licence ships in the bundle. The plugin uses no OFX support library or host-specific dependency. [Pinned SDK](https://github.com/AcademySoftwareFoundation/openfx/tree/ab779510b2655b4d11a7e01e5c521f9aa8c88976)
- DaVinci Intermediate transfer constants, breakpoints and the DWG luminance row follow Blackmagic Design's specification. [DaVinci Wide Gamut Intermediate white paper](https://documents.blackmagicdesign.com/InformationNotes/DaVinci_Resolve_17_Wide_Gamut_Intermediate.pdf)
- ACES luminance rows follow AP0 and AP1 primary definitions using their native white point. ACEScct uses the Academy's piecewise transfer. [ACES2065-1](https://docs.acescentral.com/encodings/aces2065-1/) · [ACEScg](https://docs.acescentral.com/encodings/acescg/) · [ACEScct](https://docs.acescentral.com/encodings/acescct/)
- Rec.2020 and Rec.709 Y rows derive from the specified RGB chromaticities and D65 white by scaling the primary XYZ columns to sum to the white point. [ITU-R BT.2020](https://www.itu.int/rec/R-REC-BT.2020/) · [ITU-R BT.709](https://www.itu.int/rec/R-REC-BT.709/)
- The default branch was seeded with the README-only repository initialisation commit `695a1fb6de4c4dcf2563581338542269bb08e3c7` as the PR base. Repository licence adoption remains with the owner.
- Apple Silicon packaging follows RawNode’s verification pattern of checking architecture, linked libraries and the signature after unpacking an ad hoc signed ZIP. [RawNode packaging verification](https://github.com/ryancara/RawNode/blob/main/.github/scripts/macos-package.sh)
