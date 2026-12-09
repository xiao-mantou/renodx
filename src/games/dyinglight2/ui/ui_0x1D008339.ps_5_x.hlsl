#include "../shared.h"

// ---- Created with 3Dmigoto v1.3.16 on Wed Dec 09 14:45:58 2026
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
  float4 v1 : TEXCOORD0,
  float2 v2 : TEXCOORD1,
  out float4 o0 : SV_TARGET0)
{
  float4 r0,r1;
  uint4 bitmask, uiDest;
  float4 fDest;

  r0.x = 1 + -cb0[0].x;
  r1.xyzw = t0.Sample(s0_s, v2.xy).xyzw;
  r0.y = dot(r1.xyz, float3(0.298999995,0.587000012,0.114));
  r0.x = r0.y * r0.x;
  r1.xyz = r1.xyz * cb0[0].xxx + r0.xxx;
  o0.xyzw = v1.xyzw * r1.xyzw;
  o0.xyz = renodx::color::srgb::DecodeSafe(o0.xyz);
  o0.xyz *= RENODX_GRAPHICS_WHITE_NITS / RENODX_DIFFUSE_WHITE_NITS;
  return;
}