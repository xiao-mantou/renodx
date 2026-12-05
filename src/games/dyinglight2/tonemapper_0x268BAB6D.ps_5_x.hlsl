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

#define LetterboxHalfWidth   cb0[0].x
#define LetterboxHalfHeight  cb0[0].y
#define LetterboxEnable      cb0[0].z
#define SoftClipStrength     cb0[0].w
#define Saturation           cb0[1].x
#define WhiteTemperatureK    cb0[1].y

void main(
  float4 v0 : SV_POSITION0,
  float4 v1 : TEXCOORD0,
  out float4 o0 : SV_TARGET0)
{
  float4 col = t0.SampleLevel(s0_s, v1.xy, 0);
  o0.w = col.w;
  const float4 colIn = col;

  // The 3D LUT is display referred: vanilla feeds it the output of the tone
  // mapper, which is already in [0,1]. 0x3E36DA5B no longer clips in HDR mode,
  // so the signal has to be brought into that domain first, sampled, then
  // reconstructed. ComputeMaxChannelScale is the repo's N2 normaliser
  // (tonemap/neutwo.hlsl) and is the helper the wobblylife reference uses for
  // this exact job.
  //
  // In vanilla mode scale is 1, which makes the multiply and the divide below
  // exact no-ops, so both paths run identical grade math.
  const float scale = (RENODX_TONE_MAP_TYPE == 0.f)
                          ? 1.f
                          : renodx::tonemap::neutwo::ComputeMaxChannelScale(colIn.rgb);
  col.rgb *= scale;

  // lut, exact vanilla addressing: sRGB encode, half-texel offset, sample, decode
  col.xyz = renodx::color::srgb::EncodeSafe(col.xyz);
  col.xyz = col.rgb * (31.0 / 32.0) + (0.5 / 32.0);
  col.xyz = t1.SampleLevel(s1_s, col.rgb, 0).rgb;
  col.xyz = renodx::color::srgb::DecodeSafe(col.xyz);

  // luminance-preserving white balance (vanilla)
  float3 whiteBalance = BlackbodyTint(WhiteTemperatureK);
  float3 tinted = col.xyz * whiteBalance;
  tinted *= VanillaLuma(col.xyz) / max(1e-4, VanillaLuma(tinted));
  col.xyz = (WhiteTemperatureK != 6500.0) ? tinted : col.xyz;

  // soft clip, vanilla strength and vanilla domain. This is a grade, not a
  // second compression stage: it stays on [0,1] values and the divide below
  // restores the HDR ratio, so it never needs to be extended.
  col.xyz = softclip(col.xyz, SoftClipStrength);

  // saturation by Y (vanilla)
  float luma = saturate(VanillaLuma(col.xyz));
  col.xyz = lerp(luma, col.xyz, Saturation);

  // back out of the LUT domain
  col.rgb = renodx::math::DivideSafe(col.rgb, scale.xxx, col.rgb);

  // letterbox / pillarbox mask
  bool outside = (abs(v1.w) > LetterboxHalfHeight) || (abs(v1.z) > LetterboxHalfWidth);
  o0.xyz = (LetterboxEnable > 0.0) ? (outside ? 0.0 : col.xyz) : col.xyz;
  // Linear out. The resource upgrade redirects this target to an
  // r16g16b16a16_float clone, and float has no sRGB encode, so nothing
  // downstream would undo an encode performed here.
}
