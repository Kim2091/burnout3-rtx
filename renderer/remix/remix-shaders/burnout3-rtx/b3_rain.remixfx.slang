//! remixfx effect.id      = b3_rain
//! remixfx effect.name    = Burnout 3: Falling Rain
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true

// The falling rain (src/b3replay/rain.h Rain::build, remaster-features section 38): up to 3200 streaks in a round volume
// round the camera, each a thin camera-facing quad of the corona texture (soft ends) added to the frame in the corona
// state ((Cs - 0) FIX + Cd, TEX0 MODULATE: min(texel x colour / 128, 1), Z GEQUAL, no Z write). The SDL renderer draws
// Rain's quads; here the same drops are made again from the same seeds and inputs: the time, the camera, the drops'
// velocity relative to the camera, the level and the look (keys __b3.rain.*, FrameParams::RainFx), and the drops Rain
// found under a roof come as a bit mask. One pass in 16 x 16 tiles: the tile's threads make the drops (each thread every
// 256th) and keep those whose box meets the tile, then each pixel rasterises them as the GPU does (two triangles,
// perspective-correct), tests the scene's depth (Remix's linear depth) and adds the texel. (A first version made the
// drops once into a table in a pass of their own; in game nothing of it reached the frame, remix-50-rain.) The
// projection is the camera the backend sends Remix (__b3.rain.cam*).
// Texture: corona_atlas.png's coronaglow cell (tools/render/b3coronaatlas.cpp, game data).
// Frame units: frame = display x Frame Scale, as the sun glare.

//! remixfx param.category         = Game values (set by the game every frame)
//! remixfx param.count            = int 0 [0..3264]
//! remixfx param.count.gameValue  = __b3.rain.count
//! remixfx param.t                = float 0 [0..3600] step 0.001
//! remixfx param.t.gameValue      = __b3.rain.t
//! remixfx param.eye              = float3 0 0 0 [-100000..100000] step 0.001
//! remixfx param.eye.gameValue    = __b3.rain.eye
//! remixfx param.at               = float3 0 0 1 [-1..1] step 0.001
//! remixfx param.at.gameValue     = __b3.rain.at
//! remixfx param.rel              = float3 0 -9 0 [-1000..1000] step 0.001
//! remixfx param.rel.gameValue    = __b3.rain.rel
//! remixfx param.look             = float4 16 12 9 0.024 [0..1000] step 0.001
//! remixfx param.look.gameValue   = __b3.rain.look
//! remixfx param.look2            = float4 0.35 3 0.014 48 [0..1000] step 0.001
//! remixfx param.look2.gameValue  = __b3.rain.look2
//! remixfx param.cam0             = float4 1 0 0 1 [-1000..1000] step 0.001
//! remixfx param.cam0.gameValue   = __b3.rain.cam0
//! remixfx param.cam1             = float4 0 1 0 1 [-1000..1000] step 0.001
//! remixfx param.cam1.gameValue   = __b3.rain.cam1
//! remixfx param.cam2             = float4 0 0 1 0 [-1..1] step 0.001
//! remixfx param.cam2.gameValue   = __b3.rain.cam2
//! remixfx param.cam3             = float4 0 0 0 0 [-100000..100000] step 0.001
//! remixfx param.cam3.gameValue   = __b3.rain.cam3
//! remixfx param.category         = Look
//! remixfx param.test             = bool true
//! remixfx param.test.label       = Depth Test
//! remixfx param.test.tooltip     = Hides a streak behind nearer geometry, as the game does.
//! remixfx param.frameScale       = float 0.5 [0.05..1] step 0.01
//! remixfx param.frameScale.label = Frame Scale
//! remixfx param.frameScale.tooltip = The picture is read as frame = display x this, as the game's present doubles its frame.
//! remixfx param.strength         = float 1 [0..4] step 0.01
//! remixfx param.strength.label   = Strength
//! remixfx param.strength.tooltip = Multiplies the streaks the game adds.
//! remixfx param.category         = Game values: the drops under a roof
//! remixfx param.m0 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m0.gameValue = __b3.rain.m0
//! remixfx param.m1 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m1.gameValue = __b3.rain.m1
//! remixfx param.m2 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m2.gameValue = __b3.rain.m2
//! remixfx param.m3 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m3.gameValue = __b3.rain.m3
//! remixfx param.m4 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m4.gameValue = __b3.rain.m4
//! remixfx param.m5 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m5.gameValue = __b3.rain.m5
//! remixfx param.m6 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m6.gameValue = __b3.rain.m6
//! remixfx param.m7 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m7.gameValue = __b3.rain.m7
//! remixfx param.m8 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m8.gameValue = __b3.rain.m8
//! remixfx param.m9 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m9.gameValue = __b3.rain.m9
//! remixfx param.m10 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m10.gameValue = __b3.rain.m10
//! remixfx param.m11 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m11.gameValue = __b3.rain.m11
//! remixfx param.m12 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m12.gameValue = __b3.rain.m12
//! remixfx param.m13 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m13.gameValue = __b3.rain.m13
//! remixfx param.m14 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m14.gameValue = __b3.rain.m14
//! remixfx param.m15 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m15.gameValue = __b3.rain.m15
//! remixfx param.m16 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m16.gameValue = __b3.rain.m16
//! remixfx param.m17 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m17.gameValue = __b3.rain.m17
//! remixfx param.m18 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m18.gameValue = __b3.rain.m18
//! remixfx param.m19 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m19.gameValue = __b3.rain.m19
//! remixfx param.m20 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m20.gameValue = __b3.rain.m20
//! remixfx param.m21 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m21.gameValue = __b3.rain.m21
//! remixfx param.m22 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m22.gameValue = __b3.rain.m22
//! remixfx param.m23 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m23.gameValue = __b3.rain.m23
//! remixfx param.m24 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m24.gameValue = __b3.rain.m24
//! remixfx param.m25 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m25.gameValue = __b3.rain.m25
//! remixfx param.m26 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m26.gameValue = __b3.rain.m26
//! remixfx param.m27 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m27.gameValue = __b3.rain.m27
//! remixfx param.m28 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m28.gameValue = __b3.rain.m28
//! remixfx param.m29 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m29.gameValue = __b3.rain.m29
//! remixfx param.m30 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m30.gameValue = __b3.rain.m30
//! remixfx param.m31 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m31.gameValue = __b3.rain.m31
//! remixfx param.m32 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m32.gameValue = __b3.rain.m32
//! remixfx param.m33 = float4 0 0 0 0 [0..16777216] step 1
//! remixfx param.m33.gameValue = __b3.rain.m33
//! remixfx param.category         = Checks
//! remixfx param.debug            = bool false
//! remixfx param.debug.label      = Show What The Effect Sees
//! remixfx param.debug.tooltip    = Red: the game sends drops; green: drops over this 16 x 16 tile (brighter: more); blue: a drop here hidden by nearer geometry.

static const uint kCount = 0u;
static const uint kT = 1u;
static const uint kEye = 2u;        // 3
static const uint kAt = 5u;         // 3
static const uint kRel = 8u;        // 3
static const uint kLook = 11u;      // 4: half, height, fall, exposure
static const uint kLook2 = 15u;     // 4: min_len, max_len, width, level
static const uint kCam = 19u;       // 4 x 4: right (xyz, 1 / tan x), up (xyz, 1 / tan y), forward, eye
static const uint kTest = 35u;
static const uint kFrameScale = 36u;
static const uint kStrength = 37u;
static const uint kMask = 38u;      // 136 values of 24 bits
static const uint kDebug = 174u;
static const uint kMaxDrops = 3264u;
static const float kMinWidth = 2.5f;  // pixels: a narrower streak is widened to this and dimmed by the same share
static const uint kTile = 16u;
static const uint kTileMax = 256u;  // drops one tile can gather

//! remixfx texture.atlas.file   = corona_atlas.png
//! remixfx texture.atlas.srgb   = false
//! remixfx texture.atlas.repeat = false

//! remixfx pass.composite = entry compositeMain over output read atlas write output

#include "remixfx_bindings.slangh"

REMIXFX_READ(REMIXFX_TEX_atlas)  Sampler2D<float4>   Atlas;

// rain.h Rain::hash / unit / wrap
uint rainHash(uint x) {
  x ^= x >> 16u; x *= 0x7FEB352Du; x ^= x >> 15u; x *= 0x846CA68Bu; x ^= x >> 16u;
  return x;
}
float unitOf(uint h) { return float(h >> 8u) * (1.0f / 16777216.0f); }
float wrapOf(float v) { return v - floor(v); }

uint dropCount() { return min(uint(max(remixFxParamInt(kCount), 0)), kMaxDrops); }

bool sheltered(uint i) {
  const uint v = uint(remixFxParam(kMask + i / 24u));
  return ((v >> (i % 24u)) & 1u) != 0u;
}

// a world point in output pixels and its view depth (the camera sent to Remix)
float3 toPixel(float3 p) {
  const float3 v = p - remixFxParam3(kCam + 12u);
  const float z = dot(v, remixFxParam3(kCam + 8u));
  const float x = dot(v, remixFxParam3(kCam)) / z * remixFxParam(kCam + 3u);
  const float y = dot(v, remixFxParam3(kCam + 4u)) / z * remixFxParam(kCam + 7u);
  return float3((x * 0.5f + 0.5f) * float(cb.imageSize.x), (0.5f - y * 0.5f) * float(cb.imageSize.y), z);
}

// Rain::build for drop i: its quad's corners (top left / right at the drop, bottom right / left at its tail) in pixels,
// their view depths, and its colour (GS bytes); false where Rain drops it
bool makeDrop(uint i, out float4 c01, out float4 c23, out float4 zs, out float level) {
  c01 = 0.0f; c23 = 0.0f; zs = 0.0f; level = 0.0f;
  const float4 look = remixFxParam4(kLook);
  const float4 look2 = remixFxParam4(kLook2);
  const float half = look.x, H = look.y, fall = look.z, expo = look.w;
  const float S = 2.0f * half;
  const float3 eye = remixFxParam3(kEye);
  const float3 rel = remixFxParam3(kRel);
  const float t = remixFxParam(kT);
  const uint h0 = rainHash(i * 3u + 1u), h1 = rainHash(i * 3u + 2u), h2 = rainHash(i * 3u + 3u);
  const float sx = unitOf(h0), sz = unitOf(h1), sy = unitOf(h2);
  const float fall_i = fall * (0.85f + 0.3f * unitOf(rainHash(h2 ^ 0x9E3779B9u)));
  float3 p;
  p.x = eye.x + (wrapOf((sx * S - eye.x) / S) - 0.5f) * S;
  p.z = eye.z + (wrapOf((sz * S - eye.z) / S) - 0.5f) * S;
  p.y = eye.y - 3.0f + wrapOf((sy * H - fall_i * t - (eye.y - 3.0f)) / H) * H;
  const float3 d = p - eye;
  if (dot(d, remixFxParam3(kAt)) < 0.4f) return false;
  const float dist = length(d);
  if (dist > half) return false;
  if (sheltered(i)) return false;
  float3 e = float3(rel.x * expo, rel.y * expo * (fall_i / fall), rel.z * expo);
  const float len = length(e);
  if (len < 1e-4f) return false;
  e *= clamp(len, look2.x, look2.y) / len;
  float3 s = cross(e, d);
  const float sl = length(s);
  if (sl < 1e-6f) return false;
  s *= look2.z * (1.0f + 0.04f * dist) / sl;
  float3 a = toPixel(p - s), b = toPixel(p + s), c = toPixel(p + e + s), dd = toPixel(p + e - s);
  if (min(min(a.z, b.z), min(c.z, dd.z)) < 0.05f) return false;
  // A streak under kMinWidth pixels across (most are: 1.4 cm wide) is widened to kMinWidth about its middle and dimmed by
  // the same share, so it keeps its light. Only pixel centres inside a quad are drawn here, where the game's
  // rasteriser and its texture's soft edges still show a sliver: one pixel or less fell between the centres and broke
  // into dashes (remix-73).
  float cover = 1.0f;
  {
    const float2 wa = b.xy - a.xy, wc = c.xy - dd.xy;
    const float w = max(length(wa), length(wc));
    if (w < kMinWidth && w > 1e-4f) {
      const float k = kMinWidth / w;
      const float2 ma = (a.xy + b.xy) * 0.5f, mc = (c.xy + dd.xy) * 0.5f;
      a.xy = ma - wa * 0.5f * k; b.xy = ma + wa * 0.5f * k;
      dd.xy = mc - wc * 0.5f * k; c.xy = mc + wc * 0.5f * k;
      cover = 1.0f / k;
    }
  }
  c01 = float4(a.xy, b.xy);
  c23 = float4(c.xy, dd.xy);
  zs = float4(a.z, b.z, c.z, dd.z);
  const float fade = (1.0f - dist / half) * (0.7f + 0.3f * unitOf(rainHash(h0 ^ h1)));
  level = floor(clamp(look2.w * (0.35f + 0.65f * fade), 0.0f, 255.0f));   // (the byte Rain writes)
  const bool lit = level > 0.0f;
  level *= cover;
  return lit;
}

groupshared uint gCount;
groupshared float4 gC01[kTileMax];
groupshared float4 gC23[kTileMax];
groupshared float4 gZs[kTileMax];
groupshared float gLevel[kTileMax];

// screen barycentrics of p in (a, b, c); false outside
bool bary(float2 p, float2 a, float2 b, float2 c, out float3 w) {
  const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
  w = 0.0f;
  if (abs(area) < 1e-12f) return false;
  const float w0 = ((b.x - p.x) * (c.y - p.y) - (b.y - p.y) * (c.x - p.x)) / area;
  const float w1 = ((c.x - p.x) * (a.y - p.y) - (c.y - p.y) * (a.x - p.x)) / area;
  const float w2 = 1.0f - w0 - w1;
  w = float3(w0, w1, w2);
  return all(w >= 0.0f);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID, uint2 local : SV_GroupThreadID, uint2 group : SV_GroupID) {
  const uint n = dropCount();
  const uint flat = local.y * kTile + local.x;
  if (flat == 0u) gCount = 0u;
  GroupMemoryBarrierWithGroupSync();
  if (n > 0u) {
    const float2 tlo = float2(group * kTile), thi = tlo + float(kTile);
    for (uint i = flat; i < n; i += kTile * kTile) {
      float4 c01, c23, zs;
      float level;
      if (!makeDrop(i, c01, c23, zs, level)) continue;
      const float2 lo = min(min(c01.xy, c01.zw), min(c23.xy, c23.zw));
      const float2 hi = max(max(c01.xy, c01.zw), max(c23.xy, c23.zw));
      // the box against the tile (pixel centres inside it)
      if (lo.x > thi.x || lo.y > thi.y || hi.x < tlo.x || hi.y < tlo.y) continue;
      uint slot;
      InterlockedAdd(gCount, 1u, slot);
      if (slot < kTileMax) {
        gC01[slot] = c01;
        gC23[slot] = c23;
        gZs[slot] = zs;
        gLevel[slot] = level;
      }
    }
  }
  GroupMemoryBarrierWithGroupSync();
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  const uint m = min(gCount, kTileMax);
  const bool debug = remixFxParamBool(kDebug);
  float hidden = 0.0f;
  if (m == 0u && !debug) {
    OutputColor[pixel] = src;
    return;
  }
  const float2 p = float2(pixel) + 0.5f;
  const bool test = remixFxParamBool(kTest) && remixFxHasInput(REMIXFX_INPUT_LINEAR_DEPTH);
  const float miss = abs(remixFxFrame.linearDepthMissValue);
  float scene = -1.0f;
  uint aw, ah;
  Atlas.GetDimensions(aw, ah);
  const float4 cell = float4(0.0f, 0.0f, 128.0f / 192.0f, 1.0f);   // coronaglow
  const float2 inset = 0.5f / max(cell.zw * float2(aw, ah), 1.0f);
  float3 add = 0.0f;
  for (uint k = 0u; k < m; ++k) {
    const float4 c01 = gC01[k];
    const float4 c23 = gC23[k];
    const float4 zs = gZs[k];
    const float level = gLevel[k];
    // two triangles, as the draw's indices 0 1 2, 0 2 3; corner UVs (0, 0), (1, 0), (1, 1), (0, 1)
    float3 w;
    float3 iz;
    float2 t0, t1, t2;
    if (bary(p, c01.xy, c01.zw, c23.xy, w)) {
      iz = float3(1.0f / zs.x, 1.0f / zs.y, 1.0f / zs.z);
      t0 = float2(0.0f, 0.0f); t1 = float2(1.0f, 0.0f); t2 = float2(1.0f, 1.0f);
    } else if (bary(p, c01.xy, c23.xy, c23.zw, w)) {
      iz = float3(1.0f / zs.x, 1.0f / zs.z, 1.0f / zs.w);
      t0 = float2(0.0f, 0.0f); t1 = float2(1.0f, 1.0f); t2 = float2(0.0f, 1.0f);
    } else {
      continue;
    }
    // perspective-correct: weights over the depth
    const float3 pw = w * iz;
    const float sw = pw.x + pw.y + pw.z;
    const float depth = 1.0f / sw;
    if (test) {
      if (scene < 0.0f) {
        const float z = abs(remixFxLoadLinearDepth(uv));
        scene = (miss > 0.0f && z >= miss * 0.999f) || !isfinite(z) ? 3.0e38f : z;
      }
      if (depth > scene) { hidden = 1.0f; continue; }   // Z GEQUAL: nearer geometry hides the streak
    }
    const float2 tc = (pw.x * t0 + pw.y * t1 + pw.z * t2) / sw;
    const float3 texel = Atlas.SampleLevel(cell.xy + clamp(tc, inset, 1.0f - inset) * cell.zw, 0.0f).rgb;
    // the colour: grey, blue a little more (Rain: b = c + c / 8), GS bytes / 128
    const float3 col = float3(level, level, min(255.0f, level + floor(level / 8.0f))) / 128.0f;
    add += min(texel * col, 1.0f);
  }
  const float scale = remixFxParam(kFrameScale);
  float3 outRgb = (src.rgb * scale + add * remixFxParam(kStrength)) / scale;
  if (debug) outRgb = outRgb * 0.5f + float3(n > 0u ? 0.25f : 0.0f, min(float(m) / 8.0f, 1.0f) * 0.5f, hidden * 0.5f);
  OutputColor[pixel] = float4(outRgb, src.a);
}
