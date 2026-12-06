#include "./shared.h"

// ---- Created with 3Dmigoto v1.3.16 on Wed Jul 22 13:26:02 2026
Texture2D<float4> t0 : register(t0);

SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0)
{
  float4 cb0[1];
}




// 3Dmigoto declarations
#define cmp -


void main(
  float4 v0 : SV_POSITION0,
  linear noperspective float2 v1 : TEXCOORD0,
  out float4 o0 : SV_TARGET0)
{
  float4 r0;
  uint4 bitmask, uiDest;
  float4 fDest;

  r0.xyzw = t0.SampleLevel(s0_s, v1.xy, 0).xyzw;
  r0.xyz = log2(abs(r0.xyz));
  o0.w = r0.w;
  r0.xyz = cb0[0].xxx * r0.xyz;
  o0.xyz = exp2(r0.xyz);
  if (RENODX_TONE_MAP_TYPE != 0.f) {
    // 0xAD085E81 writes directly to the r10g10b10a2_unorm HDR10 backbuffer in
    // DX12, which clamps at 1.0. Compress [0, inf) -> [0, 1) and decode in the
    // swapchain proxy right before PQ encoding.
    const float3 c = max(0.f, o0.xyz);
    o0.xyz = c / (c + 1.f);
  }
  return;
}