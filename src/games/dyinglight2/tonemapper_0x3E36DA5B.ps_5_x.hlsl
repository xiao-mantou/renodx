#include "./shared.h"
#include "./common.hlsl"

// ---- Created with 3Dmigoto v1.3.16 on Wed Jul 22 13:25:57 2026
Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0)
{
  float4 cb0[2];
}




// 3Dmigoto declarations
#define cmp -

void main(
  float4 v0 : SV_POSITION0,
  linear noperspective float2 v1 : TEXCOORD0,
  out float4 o0 : SV_TARGET0)
{
  const float exposure = t1.SampleLevel(s0_s, float2(0, 0), 0).x;
  const float4 source = t0.SampleLevel(s0_s, v1.xy, 0);
  const float3 exposed = 0.6f * (source.xyz * exposure);
  o0.w = source.w;

  // cb0[0].x..w and cb0[1].x are the five constants of the vanilla display
  // transform. The shader writes the shape out in full, so the curve is
  // analytic and both derivatives are closed form (see common.hlsl).
  const float A = cb0[0].x;
  const float B = cb0[0].y;
  const float C = cb0[0].z;
  const float D = cb0[0].w;
  const float E = cb0[1].x;

  if (RENODX_TONE_MAP_TYPE == 0.f) {
    // Vanilla, expression for expression. The original ends with
    // `saturate(r1.xyz / r0.xyz)`, which clips both ends; keeping it is what
    // makes this mode match the game, and it also emulates the RGBA8U write
    // clamp that the resource upgrade removed.
    o0.xyz = saturate(VanillaCurve(exposed, A, B, C, D, E));
  } else {
    // extended-vanilla: the curve is untouched up to its inflection and the
    // tangent line continues above it, so highlights stop being compressed
    // toward A/C. The lower bound stays because the original saturate clipped
    // negatives too, and a negative value would address the LUT in
    // 0x268BAB6D below zero. Only the upper bound is released.
    o0.xyz = max(0.f, VanillaCurveExtended(exposed, A, B, C, D, E));
  }
  return;
}
