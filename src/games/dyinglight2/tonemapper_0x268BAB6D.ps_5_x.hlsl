#include "./shared.h"
#include "./common.hlsl"

Texture2D<float4> t0 : register(t0);
Texture3D<float4> t1 : register(t1);
SamplerState s0_s : register(s0);
SamplerState s1_s : register(s1);

cbuffer cb0 : register(b0)
{
  float4 cb0[2];
}

void main(
  float4 v0 : SV_POSITION0,
  float4 v1 : TEXCOORD0,
  out float4 o0 : SV_TARGET0)
{
  const float LetterboxHalfWidth = cb0[0].x;
  const float LetterboxHalfHeight = cb0[0].y;
  const float LetterboxEnable = cb0[0].z;
  const float SoftClipStrength = cb0[0].w;
  const float Saturation = cb0[1].x;
  const float WhiteTemperatureK = cb0[1].y;

  const float4 source = t0.SampleLevel(s0_s, v1.xy, 0);
  o0.w = source.w;

  // The 3D LUT is display referred: the game feeds it the tone mapper's output,
  // which is already in [0,1]. 0x3E36DA5B stops clipping in HDR mode, so the
  // signal has to be compressed into that domain, sampled, and reconstructed.
  //
  // Bridge: n2-max-channel, the skill's Preferred class for "HDR must be
  // compressed through an SDR LUT while preserving peak/max-channel ratio"
  // (handle-sdr-tonemap-lut, Step 8). The implementation is the repo's N2
  // max-channel scale, which is what the wobblylife reference the skill cites
  // for this bridge uses as well.
  //
  // In vanilla mode the scale is exactly 1, so the multiply and the divide
  // below are exact no-ops and both modes run identical grade math.
  const float scale = (RENODX_TONE_MAP_TYPE == 0.f)
                          ? 1.f
                          : renodx::tonemap::neutwo::ComputeMaxChannelScale(source.rgb);
  float3 color = source.rgb * scale;

  // ---- vanilla grade, transcribed from the dump -------------------------
  // dump/0x268BAB6D.ps_5_0.hlsl:31-78, operation order preserved so the
  // vanilla path is bit-identical rather than merely algebraically equal.

  const float3 tint = VanillaWhiteBalanceTint(WhiteTemperatureK);

  // lines 46-53: sRGB encode, written the way the dump writes it
  {
    const float3 high = exp2(0.416666657f * log2(abs(color)));
    const float3 high_scaled = high * 1.05499995f + (-0.0549999997f);
    const float3 low = 12.9200001f * color;
    color = (0.00313080009f >= color) ? low : high_scaled;
  }

  // line 54: half-texel centred LUT address, 31/32 + 0.5/32
  color = color * 0.96875f + 0.015625f;
  color = t1.SampleLevel(s1_s, color, 0).xyz;

  // lines 56-62: sRGB decode
  {
    const float3 high = exp2(2.4000001f * log2(abs(color * 0.947867274f + 0.0521326996f)));
    const float3 low = 0.0773993805f * color;
    color = (0.0404499993f >= color) ? low : high;
  }

  // lines 63-70: luminance-preserving white balance
  {
    const float3 tinted = color * tint;
    const float3 balanced = tinted * (VanillaWhiteBalanceLuma(color)
                                      / max(9.99999975e-005f, VanillaWhiteBalanceLuma(tinted)));
    color = (WhiteTemperatureK != 6500.f) ? balanced : color;
  }

  // lines 71-75: soft clip. This is a grade, not a compression stage: it runs
  // on the LUT domain value and the divide below restores the HDR ratio, so it
  // never has to be extended.
  color = VanillaSoftClip(color, SoftClipStrength);

  // lines 76-78: saturation by Y
  {
    const float luma = saturate(VanillaSaturationLuma(color));
    color = Saturation * (color - luma) + luma;
  }

  // ---- back out of the LUT domain ---------------------------------------
  color = renodx::math::DivideSafe(color, scale.xxx, color);

  if (RENODX_TONE_MAP_TYPE != 0.f) {
    const renodx::color::grade::Config cg_config = renodx::color::grade::config::Create(
        RENODX_TONE_MAP_EXPOSURE,
        RENODX_TONE_MAP_HIGHLIGHTS,
        RENODX_TONE_MAP_SHADOWS,
        RENODX_TONE_MAP_CONTRAST,
        RENODX_TONE_MAP_FLARE,
        RENODX_TONE_MAP_SATURATION,
        RENODX_TONE_MAP_BLOWOUT,
        0.f,
        color,
        renodx::color::grade::config::hue_correction_type::INPUT,
        -1.f * (RENODX_TONE_MAP_HIGHLIGHT_SATURATION - 1.f));
    color = renodx::color::grade::config::ApplyUserColorGrading(color, cg_config);

    const float peak_ratio = max(1.f, RENODX_PEAK_WHITE_NITS / max(1.f, RENODX_DIFFUSE_WHITE_NITS));
    const float3 bt2020 = max(0.f, renodx::color::bt2020::from::BT709(max(0.f, color)));
    float3 rolled_bt2020 = bt2020;

    if (CUSTOM_PEAK_ROLLOFF_TYPE >= 1.5f) {
      rolled_bt2020 = renodx::tonemap::Neutwo(bt2020, peak_ratio);
    } else {
      const float base_start = min(1.f, peak_ratio * 0.5f);
      const float rolloff_start = lerp(base_start, peak_ratio, saturate(CUSTOM_PEAK_ROLLOFF_START));
      if (rolloff_start >= peak_ratio - 1e-4f) {
        rolled_bt2020 = min(bt2020, peak_ratio);
      } else {
        rolled_bt2020 = (CUSTOM_PEAK_ROLLOFF_TYPE >= 0.5f)
                            ? renodx::tonemap::ReinhardPiecewise(bt2020, peak_ratio, rolloff_start)
                            : renodx::tonemap::ExponentialRollOff(bt2020, rolloff_start, peak_ratio);
      }
    }

    float3 rolled_color = renodx::color::bt709::from::BT2020(rolled_bt2020);
    if (CUSTOM_PEAK_ROLLOFF_HUE_CORRECTION > 0.f) {
      const float max_c = max(color.r, max(color.g, color.b));
      float3 max_channel_ref = color;
      if (CUSTOM_PEAK_ROLLOFF_TYPE >= 1.5f) {
        if (max_c > 0.f) {
          max_channel_ref = color * (renodx::tonemap::Neutwo(max_c, peak_ratio) / max_c);
        }
      } else {
        const float base_start = min(1.f, peak_ratio * 0.5f);
        const float rolloff_start = lerp(base_start, peak_ratio, saturate(CUSTOM_PEAK_ROLLOFF_START));
        if (max_c > rolloff_start) {
          const float rolled = (rolloff_start >= peak_ratio - 1e-4f)
                                   ? peak_ratio
                                   : ((CUSTOM_PEAK_ROLLOFF_TYPE >= 0.5f)
                                          ? renodx::tonemap::ReinhardPiecewise(max_c, peak_ratio, rolloff_start)
                                          : renodx::tonemap::ExponentialRollOff(max_c, rolloff_start, peak_ratio));
          max_channel_ref = color * (rolled / max_c);
        }
      }
      rolled_color = renodx::color::correct::Hue(
          rolled_color, max_channel_ref, saturate(CUSTOM_PEAK_ROLLOFF_HUE_CORRECTION));
    }
    color = rolled_color;
  }

  // lines 79-83: letterbox / pillarbox mask
  {
    const bool outside = (LetterboxHalfWidth < abs(v1.z)) || (LetterboxHalfHeight < abs(v1.w));
    o0.xyz = (0 < LetterboxEnable) ? (outside ? 0.f : color) : color;
  }

  // Linear out. The resource upgrade redirects this target to an
  // r16g16b16a16_float clone, and float has no sRGB encode, so nothing
  // downstream would undo an encode performed here.
}
