#include "./shared.h"

Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0) {
  float4 cb0[1];
}

void main(
    float4 v0 : SV_POSITION0,
    linear noperspective float2 v1 : TEXCOORD0,
    out float3 o0 : SV_TARGET0) {
  const float dirt = t1.SampleLevel(s0_s, v1.xy, 0).x;
  const float3 bloom = t0.SampleLevel(s0_s, v1.xy, 0).xyz;

  if (RENODX_TONE_MAP_TYPE == 0.f) {
    const float3 a = -bloom * cb0[0].x + 1.f;
    const float3 b = -bloom * (cb0[0].y * dirt) + 1.f;
    o0.xyz = -a * b + 1.f;
  } else {
    // Preserve exact Screen blend inside [0, 1] while transitioning smoothly to
    // additive above 1.0 so bright bloom never inverts negative.
    const float3 safe_bloom = isfinite(bloom) ? bloom : 0.f;
    const float safe_dirt = isfinite(dirt) ? dirt : 0.f;
    const float bloom_strength = saturate(CUSTOM_BLOOM_STRENGTH);
    const float lens_dirt = saturate(CUSTOM_LENS_DIRT);
    const float3 a = max(0.f, safe_bloom * (cb0[0].x * bloom_strength));
    const float3 b = max(0.f, safe_bloom * (cb0[0].y * safe_dirt * bloom_strength * lens_dirt));
    o0.xyz = a + b - min(a, 1.f) * min(b, 1.f);
  }
}
