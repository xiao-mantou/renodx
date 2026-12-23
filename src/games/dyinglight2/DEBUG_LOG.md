# DL2 DX12 HDR Debug Log (AI-facing, minimal)

Env: DX12, Windowed, no-DLSS baseline (`src/games/dyinglight2`, branch `dl2-rewrite`).

## 1. Early DX12 Probe & Crash
- Symptom: Menu init / DX12 probe crash + log spam + 48-RT cap missing later passes.
- Fix (`d07894b8`): Added `dl2_probe_mutex` around `dl2_rt_ordinals`/`dl2_current_rtv`, keyed per-command-list RTV map by pointer (`af6ba9d7`), removed 48-RT cap, deduped DX12 logs.

## 2. Resource Upgrade & Swapchain Pitfalls (Root Causes)
- **上下分屏 / 上下复制 (Top-bottom split/duplication)**:
  - Cause: Switching DX12 swapchain to scRGB (`SetUseHDR10(false)` / `r16g16b16a16_float` in `f81306bf`).
  - Fix (`17474086`): Keep `SetUseHDR10(true)` (`r10g10b10a2_unorm` + `ENCODING_PQ`).
- **紫色斑块 / 紫屏 / 绿闪 / 脏屏 (Purple patches, green flicker, corrupted textures)**:
  - Cause: In-place hot-swap (`use_resource_view_hot_swap = true`) or wrong format/usage/index upgrades on `r8g8b8a8_typeless` or `r10g10b10a2`. In-place format replacement breaks pooled textures and hardware `_SRGB` encode/decode.
  - Fix (`b2fb6ee6`, `9559911c`): Upgrade `r8g8b8a8_typeless -> r16g16b16a16_float` with:
    - `index = 0, 1, 2` (outputs of `0x3E36DA5B`, `0x268BAB6D`, `0xBFFC45AC`)
    - `ignore_size = false` (backbuffer size)
    - `usage = 0x1ccc` (RTs with `unordered_access`; skips `0x1cc4` GBuffer/other RTs)
    - `use_resource_view_cloning = true`, `use_resource_view_hot_swap = false` (DX12 fast clone).
- **弹窗虚化背景断层 / 黑块 (`0x1BF90CDB` + `480x270` blur RT)**:
  - `0x1BF90CDB` crash cause (`e542f22c`): `3Dmigoto` decompiled `TEXCOORD1` as `float4 v2` instead of original `.cso` mask `xy` (`float2 v2`), causing DX12 `CreateGraphicsPipelineState` (`Failed to replace pipeline`) crash. Fixed to `float2 v2`.
  - Double-decode bug (`f45a107b`): `0x1BF90CDB` samples `t1` from `480x270` blur chain (`0x0DA7B0AA -> 0x6F9845EF -> 0x0745D654`), which blurs linear `UI_COMPOSITE` (`0xBFFC45AC`). Decoding `o0.xyz` double-decoded linear `t1`; fixed to decode only `v1.xyz` (`srgb::DecodeSafe(v1.xyz) * r0.xyz`).
  - 8-bit blur banding (`21dbd40a`): `480x270` `r8g8b8a8_typeless` blur RTs were not upgraded, quantizing linear darks into 8-bit bands and clipping >1.0. Added `480x270` `r8g8b8a8_typeless -> r16g16b16a16_float` fast-clone upgrade (`usage_include = render_target`).

## 3. HDR Pass Fixes (Post-Baseline)
- **Bloom (`835f1745`)**: `one_minus_dest_color + one` blend produces negative/dark artifacts when dest > 1.0. Replaced `0x78142288` with `a + b - min(a, 1.f) * min(b, 1.f)` and patched `0x78142288` + `0x80C96448` PSO/blend to `one + one`.
- **Auto-Exposure Sky Over-dimming (`3761edd8` -> `ad7a3d72`)**:
  - `0x579DE1D7`: Power mean `luma^p` (`CUSTOM_AUTO_EXPOSURE_POWER`, default `1.0`).
  - `0xC0509F0A`: Inverse `mean_p^(1/p)` + soft floor `floor_anchor = min(cb0[1].z * CUSTOM_AE_MIN_MULT, cb0[1].y)` with `sqrt(ratio)` (`CUSTOM_AE_MIN_MULT`, default `2.5`).
- **UI Decode & Coverage (`90d5552b`, `cfc2ac58`, `f482c1d5`, `d6dbbaf9`, `21dbd40a`)**:
  - Added `Log Unhooked UI Shaders` (`CustomUiProbe`) in `addon.cpp` -> captured 17 new UI shaders (`30` total + `0x1BF90CDB` = `31` UI shaders).
  - DL2 UI PS fingerprint: `v0: SV_POSITION0`, `v1: TEXCOORD0`, `v2: TEXCOORD1`, opt `v3: TEXCOORD3`, single `o0: SV_TARGET0` (no `TEXCOORD2`/`TEXCOORD5`/`NORMAL`/`SV_TARGET1`), draws to fullscreen `r8g8b8a8_typeless` (`r8g8b8a8_unorm`).
  - All UI shaders use `renodx::color::srgb::DecodeSafe` + linear `RENODX_GRAPHICS_WHITE_NITS / RENODX_DIFFUSE_WHITE_NITS`.
- **Color Grading, Hue Correction & Peak Roll-off (`a1b53443` -> `37b84110` -> `92f68870` -> `cfc2ac58`)**:
  - `ApplyUserColorGrading` (`Blowout`, `HighlightSaturation`, etc.) + Wiki `Hue Correction` (`Reinhard` / `ACES Fitted` / `NeutralSDR`, default `1.0`).
  - `0x268BAB6D` end roll-off (`Exponential`, `Reinhard Piecewise`, `neutwo::PerChannel`) in **BT.2020 per-channel**, with `0..1` `Peak Roll-off Start` (NaN-guarded when `rolloff_start >= peak_ratio - 1e-4f`).

## 4. Open / Next
- **Next**: DLSS Balanced mode (`index` / render-res vs display-res `r8g8b8a8_typeless` resource upgrade adaptation).
- `480x270` blur RT upgrade is currently hardcoded for 1080p (`1/4` res); generalize for 1440p/4K later.
- `0x80C96448` rain/screen glare intensity (check per-frame call count vs `0x78142288` dirt).

## 5. Missing Shadows Root Cause & Fix (2026-12-23, `f330700c` -> `1e88569b`)
- **Symptom**: Missing directional cast shadows on ground (`p90/p10 = 1.58` vs vanilla `3.26`, `corr = 0.469` on concrete patch; persisted across `Dx11CustomShaders=0` before `f330700c`, `Dx11ResourceUpgrades=0`, `Dx11BlendPatch=0`, `HDR10`, `scRGB`, `f45a107b..57a27a24`).
- **Root Cause (CONFIRMED)**: `mods::shader::OnCreatePipelineLayout` mutated DL2's small DX12 root signatures (`size <= 5`, 54× `size=3`, 2× `size=2`, 1× `size=2`, 1× `size=5`). Even shrinking injection from 24-DWORD push constants to a 2-DWORD root CBV (`c0cb8e03`) still broke shadows.
- **Proof**:
  - `f330700c`: Skipping `renodx::mods::shader::Use(...)` restored shadows immediately.
  - `1e88569b` (`Dx12InjectFilter` binary search):
    - `1` (`Skip 25`) & `2` (`Skip 17`) crashed (custom shaders use the large shared root signatures).
    - `5` (`Skip <= 5`) restored shadows with zero crashes.
- **Fix**: Keep `renodx::mods::shader::use_root_signature_cbv = true` (2-DWORD root CBV) and reject `params.size() <= 5u` in `on_create_pipeline_layout` along with the `(total_dwords + 2u) <= 64u` budget check. Removed temporary `Dx12InjectFilter` toggle and layout shape logging.
- **Upgrade Rules**: Keep exact dynamic `{bb_w, bb_h, 1}` rules in `OnDl2ProbeInitSwapchain` (avoids both `index={0,1,2}` reload drift and broad `1/4`/`1/16` collisions).
