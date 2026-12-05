# DL2 shader audit (machine notes)

## dump

`E:/SteamLibrary/steamapps/common/Dying Light 2/ph/work/bin/x64/renodx-dev/dump/`
ps_5_0 3435 | vs_5_0 2122 | cs_5_0 171 | cs_6_3 47 | vs_4_0 1 | ps_4_0 1
each has .hlsl + .cso + .asm. decompile failures: 0.
also: `asm/` 5730, `tonemapper-candidates.txt` (ranking unreliable, puts 268 first, real scene TM is 3E36DA5B).

ps_5_0 = SM5.0 = DXBC. valid on D3D11 and D3D12. no ps_5_1/ps_6_x present.
47 cs_6_3 present => D3D12 device was dumped; DL2 DX12 pixel shaders are still SM5.0.
=> same bytecode both APIs, same CRC, one replacement set. no separate DX12 dump needed.

`DL2Shaders` branch = 16 ps_5_0 files, cso byte-identical to the above (16/16 cmp).
It is a curated subset, not a separate API capture.

repo hash coverage: 18/19. missing: A7F77A42.

## per-hash

| hash | role | dump | runtime hit | author change | action |
|---|---|---|---|---|---|
| 3E36DA5B | scene TM | y | y | +extended curve, **-saturate** | rewrite |
| 268BAB6D | 3D LUT + WB + softclip + letterbox | y | y | +HDR branch, **+srgb::EncodeSafe** | rewrite |
| AD085E81 | pow(c, cb0[0].x) | y | n | none, byte-identical | keep as-is |
| BFFC45AC | blit | y | y | none, byte-identical | keep as-is |
| A7F77A42 | claimed CA variant of 268 | n | n | fabricated | delete |
| 4D2B3F4D | misregistered | y | - | 8 tex, o0..o3 MRT gbuffer shader | already deleted |
| 8A1C8855 | misregistered | y | - | 8 tex, o0..o3 MRT gbuffer shader | already deleted |
| 79B3C079 | misregistered | n | - | nonexistent | already deleted |
| A766966E | misregistered | n | - | nonexistent | already deleted |
| 2378686B | claimed auto exposure | n | - | nonexistent | already deleted |
| 43BA757D | claimed lens flare | n | - | nonexistent | already deleted |

black blocks = 4D2B3F4D / 8A1C8855 given a single-output tonemapper body
(declares t1:Texture3D while game binds Texture2D; o1..o3 unwritten).

no CA variant exists: of 40 ps shaders using Texture3D, only 268BAB6D contains
both 0.416666657 (1/2.4) and 0.96875 (31/32). single-output + multi-TEXCOORD
only 17B6AFDE, but it is `nointerpolation`, not a fullscreen pass.

## author delta

net new code: `VanillaToneMapExtended()` (~18 lines) + 268 HDR branch (~40 lines).
`BlackbodyTint()` and `softclip()` are exact vanilla. saturation luma differs 1e-4
(vanilla 0.2125/0.7154/0.0721 vs BT709 0.21264/0.71517/0.07219).

bug 1, 3E36DA5B:
  vanilla  `o0.xyz = saturate(r1.xyz / r0.xyz);`
  author   `o0.xyz = VanillaToneMap(exposed);`
  -> >1.0 feeds LUT address `srgbEncode(c)*31/32 + 0.5/32`, samples outside volume.

bug 2, 268BAB6D:
  author appends `o0.xyz = renodx::color::srgb::EncodeSafe(o0.xyz);`
  target is r16g16b16a16_float clone, no hardware encode. composite becomes
  sRGB-encoded -> proxy must decode sRGB, which conflicts with the vanilla path.

## runtime facts (ReShade.log 2026-10-29)

- d3d11 session. swapchain on ID3D11Device5. 16/16 hits api=d3d11.
- 0xAD085E81 / 0xA7F77A42: 0 draws.
- all replaced rtv0 = view_fmt 0xa R16G16B16A16_FLOAT 2560x1440 clone=1.
  back buffer clone is float too -> >1.0 survives to proxy.
- 3E36DA5B: t0 = 0x1a R11G11B10_FLOAT, t1 = 0x29/0x27 R32 1x1 exposure.
- 268BAB6D: t1 = 0xa 32x32x32 3D LUT.

## rebuild rules

1. 3E36DA5B: copy dump verbatim, keep `saturate`. extended curve only behind tone_map_type != 0.
2. 268BAB6D: copy dump verbatim, no trailing encode.
3. AD085E81 / BFFC45AC: copy dump verbatim.
4. delete A7F77A42. do not re-add any hash absent from dump.
5. saturation luma: use vanilla 0.2125/0.7154/0.0721 for pixel-exact vanilla mode.

## open unknowns

- 3E36DA5B cb0[0], cb0[1] never logged. comments claim both "~1.033" and "~1.34"
  asymptote; both guesses. extended-curve slope depends on them. log before rewrite.
- repo skill `handle-sdr-tonemap-lut` prefers `renodx::draw::ToneMapPass(untonemapped,
  graded_sdr, neutral_sdr)`; `extended-vanilla` is only "Situational". author's
  hand-rolled `anchoredCInfinityShoulder` + oklab saturation is not the preferred path.
- same skill: `saturate` in a Vanilla/0 path is explicitly allowed to emulate the
  original RGBA8U/UNORM write clamp after a resource upgrade.
