#include "./shared.h"

Texture2D<float4> t4 : register(t4);
Texture2D<float4> t3 : register(t3);
Texture3D<float4> t2 : register(t2);
Texture3D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);

SamplerState s2_s : register(s2);
SamplerState s1_s : register(s1);
SamplerState s0_s : register(s0);

cbuffer cb2 : register(b2) {
  float4 cb2[14];
}

cbuffer cb0 : register(b0) {
  float4 cb0[5];
}

// Keep v1 as float3 to match the original ps_5_0 input signature mask (xyz)
// and avoid DX12 CreateGraphicsPipelineState failures.
void main(
    linear noperspective float4 v0 : SV_POSITION0,
    linear noperspective float3 v1 : TEXCOORD0,
    linear noperspective float2 v2 : TEXCOORD1,
    out float4 o0 : SV_TARGET0) {
  if (cb0[2].w == 0.f) {
    o0 = float4(0.f, 0.f, 0.f, 0.f);
    return;
  }

  float4 r0;
  float4 r1;
  float4 r2;

  r0.xy = (int2)v0.xy;
  r0.zw = float2(0.f, 0.f);
  r0.x = t3.Load(int3(r0.xy, 0)).x;
  r0.yzw = -v1.xyz * r0.xxx;
  r1.xyz = v1.xyz * r0.xxx + cb2[13].xyz;
  r2.xy = cb0[3].yz * v2.xy;
  r2.xyz = t4.SampleLevel(s2_s, r2.xy, 0).xyz;
  r2.xyz = cb0[3].xxx + r2.xyz;
  r2.xyz = frac(r2.xyz);
  r2.xyz = r2.xyz * 2.f - 1.f;
  r0.x = sqrt(dot(-r0.yzw, -r0.yzw));
  r1.w = 1.f;
  r0.y = dot(r1.xyzw, cb2[6].xyzw);
  r0.z = max(0.00100000005f, r1.y);
  r0.z = cb0[1].w * r0.z;
  r0.w = 1.f - exp2(-1.44269502f * r0.z);
  r0.x = (abs(r0.z) > 1e-6f) ? ((r0.x * r0.w) / r0.z) : 0.f;
  const float fog_denom = r0.x * cb0[4].x + cb0[4].y;
  r0.x = (abs(fog_denom) > 1e-6f) ? (cb0[4].y / fog_denom) : 1.f;
  o0.w = saturate(1.f - r0.x);

  if (abs(r0.y) < 100.f) {
    const float z = sqrt(min(1.f, 0.00999999978f * abs(r0.y)));
    const float3 uvw = saturate(r2.xyz * cb0[2].xyz + float3(v2.xy, z)) * cb0[1].xyz + cb0[0].xyz;
    o0.xyz = t2.SampleLevel(s0_s, uvw, 0).xyz;
  } else if (cb0[4].z != 0.f) {
    if (abs(r0.y) < 500.f) {
      const float z = sqrt(saturate(0.00249999994f * (abs(r0.y) - 100.f)));
      const float3 uvw = saturate(r2.xyz * cb0[2].xyz + float3(v2.xy, z)) * cb0[1].xyz + cb0[0].xyz;
      o0.xyz = t1.SampleLevel(s0_s, uvw, 0).xyz;
    } else {
      const float2 uv = saturate(r2.xy * cb0[2].xy + v2.xy) * cb0[1].xy + cb0[0].xy;
      o0.xyz = t0.SampleLevel(s1_s, uv, 0).xyz;
    }
  } else {
    o0.xyz = float3(0.f, 0.f, 0.f);
  }

  if (RENODX_TONE_MAP_TYPE != 0.f && CUSTOM_VOLUMETRIC_FOG < 0.999f) {
    o0.w *= saturate(CUSTOM_VOLUMETRIC_FOG);
  }
}
