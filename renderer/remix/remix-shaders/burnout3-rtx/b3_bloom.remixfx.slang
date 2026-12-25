//! remixfx effect.id      = b3_bloom
//! remixfx effect.name    = Burnout 3: Bloom
//! remixfx effect.domain  = hdr
//! remixfx effect.enabled = true

// A modern, restrained bloom before tone mapping: only what is clearly brighter than the display's white glows (lamps,
// glints, sparks), with a small bright core that falls off smoothly over six sizes. The game's own (CB3Bloom::Render
// 0x2659C0: one quarter-size picture, clamped, and carried from frame to frame) lit large flat areas and left trails
// behind moving lights; that port is in this file's history. Nothing is kept between frames here.
// Levels are exposed scene light (image x RemixFxExposure[0] / preExposure) x Gain, the brightness the colour grade gives
// the picture after this effect (0.2 at night), so the bloom sees the picture as it will be shown. The tone curve shows 4
// at about 240 of 255. The sky never blooms, as in the game.

//! remixfx param.category        = Game values (set by the game every frame)
//! remixfx param.on              = bool false
//! remixfx param.on.label        = Bloom On
//! remixfx param.on.gameValue    = __b3.bloom.on
//! remixfx param.gain            = float 1 [0..4] step 0.001
//! remixfx param.gain.label      = Picture Gain
//! remixfx param.gain.gameValue  = __b3.bloom.gain
//! remixfx param.probe           = bool false
//! remixfx param.probe.label     = Probe Stamp (tests)
//! remixfx param.probe.tooltip   = Tests only: stamps the exposure and the share of the picture over the threshold as black and white blocks along the bottom left edge.
//! remixfx param.probe.gameValue = __b3.probe
//! remixfx param.category        = Look
//! remixfx param.strength        = float 0.05 [0..0.5] step 0.005
//! remixfx param.strength.label  = Strength
//! remixfx param.strength.tooltip = How much of the bright light is spread around it. 0 turns the bloom off.
//! remixfx param.threshold       = float 5 [0.5..32] step 0.1
//! remixfx param.threshold.label = Threshold
//! remixfx param.threshold.tooltip = Only what is brighter than this glows. 4 is the display's white.
//! remixfx param.knee            = float 0.4 [0..1] step 0.05
//! remixfx param.knee.label      = Threshold Softness
//! remixfx param.spread          = float 0.55 [0..0.95] step 0.01
//! remixfx param.spread.label    = Spread
//! remixfx param.spread.tooltip  = Low keeps the glow close to the light, high spreads it wide and faint.
//! remixfx param.limit           = float 24 [4..200] step 1
//! remixfx param.limit.label     = Highlight Limit
//! remixfx param.limit.tooltip   = Brighter pixels count as this bright, so one glint cannot light up the picture.

static const uint kOn = 0u;
static const uint kGain = 1u;
static const uint kProbe = 2u;
static const uint kStrength = 3u;
static const uint kThreshold = 4u;
static const uint kKnee = 5u;
static const uint kSpread = 6u;
static const uint kLimit = 7u;

//! remixfx texture.b1 = rgba16f div 2
//! remixfx texture.b2 = rgba16f div 4
//! remixfx texture.b3 = rgba16f div 8
//! remixfx texture.b4 = rgba16f div 16
//! remixfx texture.b5 = rgba16f div 32
//! remixfx texture.b6 = rgba16f div 64

//! remixfx pass.bright    = entry brightMain    over b1 write b1
//! remixfx pass.down2     = entry down2Main     over b2 read b1 write b2
//! remixfx pass.down3     = entry down3Main     over b3 read b2 write b3
//! remixfx pass.down4     = entry down4Main     over b4 read b3 write b4
//! remixfx pass.down5     = entry down5Main     over b5 read b4 write b5
//! remixfx pass.down6     = entry down6Main     over b6 read b5 write b6
//! remixfx pass.up5       = entry up5Main       over b5 read b6 write b5
//! remixfx pass.up4       = entry up4Main       over b4 read b5 write b4
//! remixfx pass.up3       = entry up3Main       over b3 read b4 write b3
//! remixfx pass.up2       = entry up2Main       over b2 read b3 write b2
//! remixfx pass.up1       = entry up1Main       over b1 read b2 write b1
//! remixfx pass.composite = entry compositeMain over output read b1 write output

#include "remixfx_bindings.slangh"

REMIXFX_READ(REMIXFX_TEX_b1)  Texture2D<float4>   B1;
REMIXFX_WRITE(REMIXFX_TEX_b1) RWTexture2D<float4> B1Out;
REMIXFX_READ(REMIXFX_TEX_b2)  Texture2D<float4>   B2;
REMIXFX_WRITE(REMIXFX_TEX_b2) RWTexture2D<float4> B2Out;
REMIXFX_READ(REMIXFX_TEX_b3)  Texture2D<float4>   B3;
REMIXFX_WRITE(REMIXFX_TEX_b3) RWTexture2D<float4> B3Out;
REMIXFX_READ(REMIXFX_TEX_b4)  Texture2D<float4>   B4;
REMIXFX_WRITE(REMIXFX_TEX_b4) RWTexture2D<float4> B4Out;
REMIXFX_READ(REMIXFX_TEX_b5)  Texture2D<float4>   B5;
REMIXFX_WRITE(REMIXFX_TEX_b5) RWTexture2D<float4> B5Out;
REMIXFX_READ(REMIXFX_TEX_b6)  Texture2D<float4>   B6;
REMIXFX_WRITE(REMIXFX_TEX_b6) RWTexture2D<float4> B6Out;

bool passOut(uint2 pixel) { return any(pixel >= cb.dispatchSize); }
float2 passUv(uint2 pixel) { return (float2(pixel) + 0.5f) / float2(max(cb.dispatchSize, uint2(1u, 1u))); }
float3 finite0(float3 v) { return select(isfinite(v), max(v, 0.0f), float3(0.0f)); }

// shown light per unit of the HDR image
float toShown() {
  const float e = remixFxHasInput(REMIXFX_INPUT_EXPOSURE) ? RemixFxExposure[0] : 1.0f;
  const float k = e / max(remixFxFrame.preExposure, 1e-20f) * remixFxParam(kGain);
  return isfinite(k) && k > 0.0f ? k : 1.0f;
}
bool isSky(float2 uv) {
  if (!remixFxHasInput(REMIXFX_INPUT_LINEAR_DEPTH)) return false;
  const float miss = abs(remixFxFrame.linearDepthMissValue);
  const float z = abs(remixFxLoadLinearDepth(uv));
  return (miss > 0.0f && z >= miss * 0.999f) || !isfinite(z);
}
float3 shownAt(float2 uv) { return isSky(uv) ? float3(0.0f) : finite0(InputColor.SampleLevel(uv, 0.0f).rgb * toShown()); }

// what lies over the threshold, with a soft start, so nothing pops in; hues are kept
float3 bright(float3 c) {
  const float l = max(c.r, max(c.g, c.b));
  if (l <= 1e-4f) return 0.0f;
  c *= min(1.0f, remixFxParam(kLimit) / l);
  const float v = min(l, remixFxParam(kLimit)), t = remixFxParam(kThreshold), k = max(remixFxParam(kKnee) * t, 1e-3f);
  const float s = clamp(v - t + k, 0.0f, 2.0f * k);
  return c * (max(s * s / (4.0f * k), v - t) / max(v, 1e-4f));
}

// the four output pixels under a half-size one, bright ones weighted down so that single glints do not flicker
[shader("compute")]
[numthreads(8, 8, 1)]
void brightMain(uint2 pixel : SV_DispatchThreadID) {
  if (passOut(pixel)) return;
  if (!remixFxParamBool(kOn)) { B1Out[pixel] = 0.0f; return; }
  const float2 uv = passUv(pixel);
  float3 sum = 0.0f;
  float weight = 0.0f;
  [unroll] for (int y = 0; y < 2; ++y)
    [unroll] for (int x = 0; x < 2; ++x) {
      const float3 b = bright(shownAt(uv + (float2(x, y) - 0.5f) * cb.invImageSize));
      const float w = 1.0f / (1.0f + max(b.r, max(b.g, b.b)));
      sum += b * w;
      weight += w;
    }
  B1Out[pixel] = float4(sum / weight, 1.0f);
}

// 13 taps (Jimenez 2014): no flicker and no blocks from moving lights
float3 down(Texture2D<float4> s, float2 uv) {
  uint w, h;
  s.GetDimensions(w, h);
  const float2 t = 1.0f / float2(w, h);
#define TAP(X, Y) s.SampleLevel(RemixFxSceneLinearSampler, uv + float2(X, Y) * t, 0.0f).rgb
  const float3 inner = TAP(-1, -1) + TAP(1, -1) + TAP(-1, 1) + TAP(1, 1);
  const float3 cross_ = TAP(0, -2) + TAP(-2, 0) + TAP(2, 0) + TAP(0, 2);
  const float3 corner = TAP(-2, -2) + TAP(2, -2) + TAP(-2, 2) + TAP(2, 2);
  return inner * 0.125f + cross_ * 0.0625f + corner * 0.03125f + TAP(0, 0) * 0.125f;
}
float3 tent(Texture2D<float4> s, float2 uv) {
  uint w, h;
  s.GetDimensions(w, h);
  const float2 t = 1.0f / float2(w, h);
  return (TAP(-1, -1) + TAP(1, -1) + TAP(-1, 1) + TAP(1, 1) + 2.0f * (TAP(0, -1) + TAP(-1, 0) + TAP(1, 0) + TAP(0, 1)) + 4.0f * TAP(0, 0)) / 16.0f;
#undef TAP
}
[shader("compute")] [numthreads(8, 8, 1)]
void down2Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B2Out[pixel] = float4(down(B1, passUv(pixel)), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void down3Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B3Out[pixel] = float4(down(B2, passUv(pixel)), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void down4Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B4Out[pixel] = float4(down(B3, passUv(pixel)), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void down5Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B5Out[pixel] = float4(down(B4, passUv(pixel)), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void down6Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B6Out[pixel] = float4(down(B5, passUv(pixel)), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void up5Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B5Out[pixel] = float4(lerp(B5Out[pixel].rgb, tent(B6, passUv(pixel)), saturate(remixFxParam(kSpread))), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void up4Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B4Out[pixel] = float4(lerp(B4Out[pixel].rgb, tent(B5, passUv(pixel)), saturate(remixFxParam(kSpread))), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void up3Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B3Out[pixel] = float4(lerp(B3Out[pixel].rgb, tent(B4, passUv(pixel)), saturate(remixFxParam(kSpread))), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void up2Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B2Out[pixel] = float4(lerp(B2Out[pixel].rgb, tent(B3, passUv(pixel)), saturate(remixFxParam(kSpread))), 1.0f); }
[shader("compute")] [numthreads(8, 8, 1)]
void up1Main(uint2 pixel : SV_DispatchThreadID) { if (!passOut(pixel)) B1Out[pixel] = float4(lerp(B1Out[pixel].rgb, tent(B2, passUv(pixel)), saturate(remixFxParam(kSpread))), 1.0f); }

// Tests (__b3.probe, B3_REMIX_PROBE): 32 blocks of 6 x 8 pixels along the bottom left edge, black (0) or white (far over
// the display's white, so the tone mapper leaves them white): bits 0-3 1 0 1 1, 4-15 round((log2 exposure + 32) x 64),
// 16-27 the share of a 64 x 36 grid of the picture over the threshold (the sky left out) x 4095, 28-31 0 1 1 0.
// probe_read.py reads them.
bool probeStamp(uint2 pixel, out float v) {
  v = 0.0f;
  const uint w = 6u, h = 8u;
  if (pixel.y + h < cb.imageSize.y || pixel.x >= 32u * w) return false;
  const uint bit = pixel.x / w;
  const float e = remixFxHasInput(REMIXFX_INPUT_EXPOSURE) ? RemixFxExposure[0] : 1.0f;
  const uint ecode = uint(clamp((log2(max(e, 1e-12f)) + 32.0f) * 64.0f + 0.5f, 0.0f, 4095.0f));
  uint scode = 0u;
  if (bit >= 16u && bit < 28u) {
    const float c = remixFxParam(kThreshold);
    uint n = 0u;
    for (uint y = 0u; y < 36u; ++y)
      for (uint x = 0u; x < 64u; ++x) {
        const float3 f = shownAt((float2(x, y) + 0.5f) / float2(64.0f, 36.0f));
        n += max(f.r, max(f.g, f.b)) > c ? 1u : 0u;
      }
    scode = uint(float(n) / 2304.0f * 4095.0f + 0.5f);
  }
  uint b = 0u;
  if (bit < 4u) b = (0xDu >> bit) & 1u;                // 1 0 1 1
  else if (bit < 16u) b = (ecode >> (bit - 4u)) & 1u;
  else if (bit < 28u) b = (scode >> (bit - 16u)) & 1u;
  else b = (0x6u >> (bit - 28u)) & 1u;                 // 0 1 1 0
  v = b != 0u ? 1.0e4f : 0.0f;
  return true;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  float stamp;
  if (remixFxParamBool(kProbe) && probeStamp(pixel, stamp)) {
    OutputColor[pixel] = float4(stamp, stamp, stamp, src.a);
    return;
  }
  if (!remixFxParamBool(kOn) || remixFxParam(kStrength) <= 0.0f) {
    OutputColor[pixel] = src;
    return;
  }
  const float3 glow = finite0(tent(B1, uv)) * remixFxParam(kStrength) / toShown();
  OutputColor[pixel] = float4(src.rgb + glow, src.a);
}
