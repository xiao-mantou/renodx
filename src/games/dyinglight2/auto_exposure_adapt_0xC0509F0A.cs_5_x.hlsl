#include "./shared.h"

Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);
RWTexture2D<float4> u0 : register(u0);

cbuffer cb0 : register(b0) {
  float4 cb0[3];
}

groupshared float2 gs_accum[64];

[numthreads(8, 8, 1)]
void main(
    uint3 group_id : SV_GroupID,
    uint3 group_thread_id : SV_GroupThreadID,
    uint group_index : SV_GroupIndex) {
  const uint2 px = group_id.xy * 16u + group_thread_id.xy * 2u;
  const float2 uv = float2(px) * cb0[0].zw - float2(0.5f, -0.5f) * cb0[0].zw;

  const float4 l_g = t0.GatherRed(s0_s, uv);
  const float4 w_g = t0.GatherGreen(s0_s, uv);

  const uint2 bounds = (uint2)cb0[0].xy;
  float2 local_sum = float2(0.f, 0.f);
  if (px.x <= bounds.x && px.y <= bounds.y) {
    local_sum += float2(l_g.z * w_g.z, w_g.z);
  }
  if ((px.x + 1u) <= bounds.x && px.y <= bounds.y) {
    local_sum += float2(l_g.w * w_g.w, w_g.w);
  }
  if (px.x <= bounds.x && (px.y + 1u) <= bounds.y) {
    local_sum += float2(l_g.y * w_g.y, w_g.y);
  }
  if ((px.x + 1u) <= bounds.x && (px.y + 1u) <= bounds.y) {
    local_sum += float2(l_g.x * w_g.x, w_g.x);
  }

  gs_accum[group_index] = local_sum;
  GroupMemoryBarrierWithGroupSync();

  [unroll]
  for (uint stride = 32u; stride > 0u; stride >>= 1) {
    if (group_index < stride) {
      gs_accum[group_index] += gs_accum[group_index + stride];
    }
    GroupMemoryBarrierWithGroupSync();
  }

  if (group_index == 0u) {
    const float2 total = gs_accum[0];
    const float mean_p = (total.y > 0.f && isfinite(total.x) && isfinite(total.y))
                             ? max(0.f, total.x / total.y)
                             : 0.f;
    const float p = (RENODX_TONE_MAP_TYPE == 0.f) ? 1.f : clamp(CUSTOM_AUTO_EXPOSURE_POWER, 0.1f, 1.0f);
    const float avg_luma_raw = (p >= 0.999f)
                                   ? mean_p
                                   : ((mean_p > 0.f) ? pow(mean_p, 1.f / p) : 0.f);
    const float avg_luma = max(0.001f, isfinite(avg_luma_raw) ? avg_luma_raw : 0.f);
    float target_exposure = cb0[2].y / avg_luma;
    if (RENODX_TONE_MAP_TYPE != 0.f && CUSTOM_AE_MIN_MULT > 1.f) {
      const float floor_anchor = min(cb0[1].z * CUSTOM_AE_MIN_MULT, cb0[1].y);
      if (target_exposure < floor_anchor && floor_anchor > 1e-6f) {
        const float clamped_target = max(target_exposure, cb0[1].z);
        const float ratio = max(clamped_target / floor_anchor, 0.f);
        target_exposure = floor_anchor * sqrt(ratio);
      }
    }
    if (RENODX_TONE_MAP_TYPE != 0.f && CUSTOM_AE_MAX_DIV > 1.f) {
      const float ae_min = max(cb0[1].z, 1e-6f);
      const float ae_max = max(cb0[1].y, ae_min);
      const float ceil_anchor = max(ae_max / CUSTOM_AE_MAX_DIV, ae_min);
      if (target_exposure > ceil_anchor && ceil_anchor > 1e-6f) {
        const float clamped_target = min(target_exposure, ae_max);
        const float ratio = max(clamped_target / ceil_anchor, 1.f);
        target_exposure = ceil_anchor * sqrt(ratio);
      }
    }
    if (RENODX_TONE_MAP_TYPE != 0.f && CUSTOM_AE_STRENGTH < 0.999f) {
      const float ae_min = max(cb0[1].z, 1e-6f);
      const float ae_max = max(cb0[1].y, ae_min);
      const float ae_pivot = sqrt(ae_min * ae_max);
      const float damped = ae_pivot * pow(max(target_exposure / max(ae_pivot, 1e-6f), 1e-6f),
                                          clamp(CUSTOM_AE_STRENGTH, 0.f, 1.f));
      if (isfinite(damped)) {
        target_exposure = damped;
      }
    }

    const float prev_raw = u0[uint2(0u, 0u)].x;
    const bool reset_history = !isfinite(prev_raw) || (prev_raw == -1.0f) || (cb0[1].w > 0.f);
    float curr = target_exposure;
    float prev = reset_history ? target_exposure : ((cb0[2].x > 0.f) ? prev_raw : target_exposure);

    const float prev_p = exp2(0.125f * log2(max(1e-12f, abs(prev))));
    const float curr_p = exp2(0.125f * log2(max(1e-12f, abs(curr))));
    const float alpha = 1.f - exp2(1.44269502f * cb0[1].x);
    const float blended_p = (prev_p - curr_p) * alpha + curr_p;
    float adapted = blended_p * blended_p;
    adapted = adapted * adapted;
    adapted = adapted * adapted;

    adapted = max(cb0[1].z, adapted);
    adapted = min(cb0[1].y, adapted);
    if (!isfinite(adapted)) {
      const float lo = min(cb0[1].z, cb0[1].y);
      const float hi = max(cb0[1].z, cb0[1].y);
      adapted = clamp(target_exposure, lo, hi);
    }

    u0[uint2(0u, 0u)] = float4(adapted, adapted, adapted, adapted);
  }
}
