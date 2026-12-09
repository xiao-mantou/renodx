#include "../shared.h"

// ---- Created with 3Dmigoto v1.3.16 on Wed Dec 09 14:45:44 2026
Texture2D<float4> t2 : register(t2);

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
  float4 v1 : TEXCOORD0,
  float2 v2 : TEXCOORD1,
  out float4 o0 : SV_TARGET0)
{
  float4 r0,r1;
  uint4 bitmask, uiDest;
  float4 fDest;

  r0.x = t2.Sample(s0_s, v2.xy).x;
  r0.x = r0.x * cb0[1].z + cb0[1].w;
  r0.x = saturate(r0.x * cb0[1].x + cb0[1].y);
  r0.y = t1.Sample(s0_s, v2.xy).x;
  r0.y = r0.y * cb0[0].z + cb0[0].w;
  r0.y = saturate(r0.y * cb0[0].x + cb0[0].y);
  r0.y = 1 + -r0.y;
  r1.xyzw = t0.Sample(s0_s, v2.xy).xyzw;
  r0.y = r1.w * r0.y;
  r1.w = r0.y * r0.x;
  o0.xyzw = v1.xyzw * r1.xyzw;
  o0.xyz = renodx::color::srgb::DecodeSafe(o0.xyz);
  o0.xyz *= RENODX_GRAPHICS_WHITE_NITS / RENODX_DIFFUSE_WHITE_NITS;
  return;
}