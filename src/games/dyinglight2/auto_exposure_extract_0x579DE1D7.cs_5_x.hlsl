#include "./shared.h"

Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s1_s : register(s1);
SamplerState s0_s : register(s0);
RWTexture2D<float4> u0 : register(u0);

cbuffer cb0 : register(b0) {
  float4 cb0[2];
}

groupshared float3 gs_accum[4][64];

float SafePowerLuma(float3 rgb, float p, float min_luma, float max_luma) {
  float luma = dot(float3(0.212500006f, 0.715399981f, 0.0720999986f), rgb);
  if (!isfinite(luma)) return 0.f;
  luma = max(0.f, luma);
  if (min_luma > 0.f) {
    luma = max(luma, min_luma);
  }
  if (max_luma > 0.f) {
    luma = min(luma, max(max_luma, min_luma));
  }
  if (p < 0.999f && luma > 0.f) {
    luma = pow(luma, p);
  }
  return luma;
}

[numthreads(16, 16, 1)]
void main(
    uint3 group_id : SV_GroupID,
    uint3 group_thread_id : SV_GroupThreadID) {
  const uint gx = group_thread_id.x;
  const uint gy = group_thread_id.y;
  const uint2 px = group_id.xy * 32u + uint2(gx, gy) * 2u;

  const float2 uv_t1 = float2(px) * cb0[1].xy;
  const float2 uv_t0 = uv_t1 - cb0[0].xy;

  float w00 = t1.SampleLevel(s1_s, uv_t1, 0).x * cb0[1].w + cb0[1].z;
  float w10 = t1.SampleLevel(s1_s, uv_t1, 0, int2(1, 0)).x * cb0[1].w + cb0[1].z;
  float w01 = t1.SampleLevel(s1_s, uv_t1, 0, int2(0, 1)).x * cb0[1].w + cb0[1].z;
  float w11 = t1.SampleLevel(s1_s, uv_t1, 0, int2(1, 1)).x * cb0[1].w + cb0[1].z;
  w00 = isfinite(w00) ? w00 : 0.f;
  w10 = isfinite(w10) ? w10 : 0.f;
  w01 = isfinite(w01) ? w01 : 0.f;
  w11 = isfinite(w11) ? w11 : 0.f;

  const float4 r = t0.GatherRed(s0_s, uv_t0);
  const float4 g = t0.GatherGreen(s0_s, uv_t0);
  const float4 b = t0.GatherBlue(s0_s, uv_t0);

  const float p = (RENODX_TONE_MAP_TYPE == 0.f) ? 1.f : clamp(CUSTOM_AUTO_EXPOSURE_POWER, 0.1f, 1.0f);
  const float min_luma = (RENODX_TONE_MAP_TYPE == 0.f) ? 0.f : max(0.f, CUSTOM_AE_METER_MIN);
  const float max_luma = (RENODX_TONE_MAP_TYPE == 0.f) ? 0.f : max(0.f, CUSTOM_AE_METER_MAX);

  const float l00 = SafePowerLuma(float3(r.z, g.z, b.z), p, min_luma, max_luma);
  const float l10 = SafePowerLuma(float3(r.w, g.w, b.w), p, min_luma, max_luma);
  const float l01 = SafePowerLuma(float3(r.y, g.y, b.y), p, min_luma, max_luma);
  const float l11 = SafePowerLuma(float3(r.x, g.x, b.x), p, min_luma, max_luma);

  const uint2 bounds = (uint2)cb0[0].zw;
  float3 local_sum = float3(0.f, 0.f, 0.f);
  if (px.x <= bounds.x && px.y <= bounds.y) {
    local_sum += float3(l00 * w00, w00, 1.f);
  }
  if ((px.x + 1u) <= bounds.x && px.y <= bounds.y) {
    local_sum += float3(l10 * w10, w10, 1.f);
  }
  if (px.x <= bounds.x && (px.y + 1u) <= bounds.y) {
    local_sum += float3(l01 * w01, w01, 1.f);
  }
  if ((px.x + 1u) <= bounds.x && (px.y + 1u) <= bounds.y) {
    local_sum += float3(l11 * w11, w11, 1.f);
  }

  const uint sub_x = gx >> 3;
  const uint sub_y = gy >> 3;
  const uint sub_idx = sub_y * 2u + sub_x;
  const uint local_tid = (gy & 7u) * 8u + (gx & 7u);

  gs_accum[sub_idx][local_tid] = local_sum;
  GroupMemoryBarrierWithGroupSync();

  [unroll]
  for (uint stride = 32u; stride > 0u; stride >>= 1) {
    if (local_tid < stride) {
      gs_accum[sub_idx][local_tid] += gs_accum[sub_idx][local_tid + stride];
    }
    GroupMemoryBarrierWithGroupSync();
  }

  if (local_tid == 0u) {
    const float3 total = gs_accum[sub_idx][0];
    const float avg_luma_p = (total.y > 0.f) ? (total.x / total.y) : 0.f;
    const float avg_weight = (total.z > 0.f) ? (total.y / total.z) : 0.f;
    u0[group_id.xy * 2u + uint2(sub_x, sub_y)] = float4(avg_luma_p, avg_weight, avg_luma_p, avg_luma_p);
  }
}
