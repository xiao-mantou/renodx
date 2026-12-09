#include "../shared.h"

// ---- Created with 3Dmigoto v1.3.16 on Wed Jul 22 13:25:57 2026
Texture2D<float4> t2 : register(t2);

Texture2D<float4> t1 : register(t1);

Texture2D<float4> t0 : register(t0);

SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0)
{
  float4 cb0[3];
}




// 3Dmigoto declarations
#define cmp -


void main(
  float4 v0 : SV_POSITION0,
  float4 v1 : TEXCOORD0,
  float2 v2 : TEXCOORD1,
  out float4 o0 : SV_TARGET0)
{
  float4 r0,r1,r2;
  uint4 bitmask, uiDest;
  float4 fDest;

  r0.x = t1.Sample(s0_s, v2.xy).x;
  r0.x = r0.x * cb0[1].z + cb0[1].w;
  r0.x = saturate(r0.x * cb0[1].x + cb0[1].y);
  r0.x = 1 + -r0.x;
  r1.xyz = float3(1,1,1);
  r2.xyzw = t0.Sample(s0_s, v2.xy).xyzw;
  r1.w = r2.x;
  r2.xyzw = cb0[0].zzzz * r2.xyzw;
  r1.xyzw = r1.xyzw * cb0[0].wwww + r2.xyzw;
  r1.xyzw = v1.xyzw * r1.xyzw;
  r0.x = r1.w * r0.x;
  o0.xyz = r1.xyz;
  r0.y = t2.Sample(s0_s, v2.xy).x;
  r0.y = r0.y * cb0[2].z + cb0[2].w;
  r0.y = saturate(r0.y * cb0[2].x + cb0[2].y);
  o0.w = r0.x * r0.y;
  o0.xyz = renodx::color::srgb::DecodeSafe(o0.xyz);
  o0.xyz *= RENODX_GRAPHICS_WHITE_NITS / RENODX_DIFFUSE_WHITE_NITS;
  return;
}