#ifndef SRC_DYINGLIGHT2_SHARED_H_
#define SRC_DYINGLIGHT2_SHARED_H_

struct ShaderInjectData {
  float peak_white_nits;
  float diffuse_white_nits;
  float graphics_white_nits;
  float tone_map_type;

  float tone_map_exposure;
  float tone_map_highlights;
  float tone_map_shadows;
  float tone_map_contrast;

  float tone_map_saturation;
  float tone_map_highlight_saturation;
  float tone_map_blowout;
  float tone_map_flare;

  // Final composite transfer function handed to the swapchain proxy.
  // 0 = none (linear), 1 = sRGB, 2 = gamma 2.2, 3 = gamma 2.4.
  float swap_chain_decoding;
  float custom_auto_exposure_power;
  float custom_ae_min_mult;
  float custom_peak_rolloff_type;
  float custom_peak_rolloff_start;
  float custom_hue_correction_method;
  float custom_hue_correction;
  float custom_ae_strength;
  float custom_lut_strength;
  float custom_lens_dirt;
  float custom_bloom_strength;
  float custom_ae_max_div;
  float custom_show_ae;
  float custom_ae_meter_min;
  float custom_ae_meter_max;
  float custom_volumetric_fog;
};

#ifndef __cplusplus
#if ((__SHADER_TARGET_MAJOR == 5 && __SHADER_TARGET_MINOR >= 1) || __SHADER_TARGET_MAJOR >= 6)
cbuffer shader_injection : register(b13, space50) {
#elif (__SHADER_TARGET_MAJOR < 5) || ((__SHADER_TARGET_MAJOR == 5) && (__SHADER_TARGET_MINOR < 1))
cbuffer shader_injection : register(b13) {
#endif
  ShaderInjectData shader_injection : packoffset(c0);
}

#define RENODX_TONE_MAP_TYPE                   shader_injection.tone_map_type
#define RENODX_PEAK_WHITE_NITS                 shader_injection.peak_white_nits
#define RENODX_DIFFUSE_WHITE_NITS              shader_injection.diffuse_white_nits
#define RENODX_GRAPHICS_WHITE_NITS             shader_injection.graphics_white_nits
#define RENODX_TONE_MAP_EXPOSURE               shader_injection.tone_map_exposure
#define RENODX_TONE_MAP_HIGHLIGHTS             shader_injection.tone_map_highlights
#define RENODX_TONE_MAP_SHADOWS                shader_injection.tone_map_shadows
#define RENODX_TONE_MAP_CONTRAST               shader_injection.tone_map_contrast
#define RENODX_TONE_MAP_SATURATION             shader_injection.tone_map_saturation
#define RENODX_TONE_MAP_HIGHLIGHT_SATURATION   shader_injection.tone_map_highlight_saturation
#define RENODX_TONE_MAP_BLOWOUT                shader_injection.tone_map_blowout
#define RENODX_TONE_MAP_FLARE                  shader_injection.tone_map_flare

#define RENODX_SWAP_CHAIN_DECODING             shader_injection.swap_chain_decoding
#define CUSTOM_AUTO_EXPOSURE_POWER             shader_injection.custom_auto_exposure_power
#define CUSTOM_AE_MIN_MULT                     shader_injection.custom_ae_min_mult
#define CUSTOM_PEAK_ROLLOFF_TYPE               shader_injection.custom_peak_rolloff_type
#define CUSTOM_PEAK_ROLLOFF_START              shader_injection.custom_peak_rolloff_start
#define CUSTOM_HUE_CORRECTION_METHOD           shader_injection.custom_hue_correction_method
#define CUSTOM_HUE_CORRECTION                  shader_injection.custom_hue_correction
#define CUSTOM_AE_STRENGTH                     shader_injection.custom_ae_strength
#define CUSTOM_LUT_STRENGTH                    shader_injection.custom_lut_strength
#define CUSTOM_LENS_DIRT                       shader_injection.custom_lens_dirt
#define CUSTOM_BLOOM_STRENGTH                  shader_injection.custom_bloom_strength
#define CUSTOM_AE_MAX_DIV                      shader_injection.custom_ae_max_div
#define CUSTOM_SHOW_AE                         shader_injection.custom_show_ae
#define CUSTOM_AE_METER_MIN                    shader_injection.custom_ae_meter_min
#define CUSTOM_AE_METER_MAX                    shader_injection.custom_ae_meter_max
#define CUSTOM_VOLUMETRIC_FOG                  shader_injection.custom_volumetric_fog

#include "../../shaders/renodx.hlsl"

#endif

#endif  // SRC_DYINGLIGHT2_SHARED_H_
