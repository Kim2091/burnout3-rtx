//! remixfx effect.id      = b3_sun_glare
//! remixfx effect.name    = Burnout 3: Sun Glare
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true

// The game's sun corona and lens flare (CB3SunRenderer::RenderCorona 0x24BF60, the port's shaders/sun.vert + sun.frag,
// docs/native-renderer.md section 21): up to 13 sprites cut from the route's corona sheet, each TEX0 MODULATE
// (texel x vertex colour x 255 / 128, clamped to 1) added to the frame (ALPHA 0x48 = Cs x As + Cd), As being the share
// of open sky in the box round the sun (OcclusionTest). The sprites' places, sheet UVs and colours come from the game
// every frame (src/b3gfx/b3gfx_remix_fx.h, keys __b3.sun.*): the layout is the game's own table and is not copied
// here. The sky test reads Remix's depth: a pixel of the box is open sky where the primary ray hit nothing.
// sun_corona_atlas.png holds every route's sheet (made from the disc at install time: game data, not in the
// repository); the backend picks the route's place in it (__b3.sun.sheet). Frame units: frame = display x Frame Scale.

//! remixfx param.category         = Game values (set by the game every frame)
//! remixfx param.on               = bool false
//! remixfx param.on.gameValue     = __b3.sun.on
//! remixfx param.test             = bool true
//! remixfx param.test.label       = Sky Test
//! remixfx param.test.gameValue   = __b3.sun.test
//! remixfx param.sheet            = float4 0 0 1 1 [0..1] step 0.001
//! remixfx param.sheet.gameValue  = __b3.sun.sheet
//! remixfx param.box              = float4 -0.1 -0.1 0.1 0.1 [-1..1] step 0.001
//! remixfx param.box.gameValue    = __b3.sun.box
//! remixfx param.count            = int 0 [0..13]
//! remixfx param.count.gameValue  = __b3.sun.count
//! remixfx param.category         = Look
//! remixfx param.frameScale       = float 0.5 [0.05..1] step 0.01
//! remixfx param.frameScale.label = Frame Scale
//! remixfx param.frameScale.tooltip = The picture is read as frame = display x this, as the game's present doubles its frame.
//! remixfx param.strength         = float 1 [0..4] step 0.01
//! remixfx param.strength.label   = Strength
//! remixfx param.strength.tooltip = Multiplies the glare the game adds.
//! remixfx param.category         = Game values: the sprites
//! remixfx param.rect0 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect0.gameValue = __b3.sun.rect0
//! remixfx param.rect1 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect1.gameValue = __b3.sun.rect1
//! remixfx param.rect2 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect2.gameValue = __b3.sun.rect2
//! remixfx param.rect3 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect3.gameValue = __b3.sun.rect3
//! remixfx param.rect4 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect4.gameValue = __b3.sun.rect4
//! remixfx param.rect5 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect5.gameValue = __b3.sun.rect5
//! remixfx param.rect6 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect6.gameValue = __b3.sun.rect6
//! remixfx param.rect7 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect7.gameValue = __b3.sun.rect7
//! remixfx param.rect8 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect8.gameValue = __b3.sun.rect8
//! remixfx param.rect9 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect9.gameValue = __b3.sun.rect9
//! remixfx param.rect10 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect10.gameValue = __b3.sun.rect10
//! remixfx param.rect11 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect11.gameValue = __b3.sun.rect11
//! remixfx param.rect12 = float4 0 0 0 0 [-100..100] step 0.001
//! remixfx param.rect12.gameValue = __b3.sun.rect12
//! remixfx param.uv0 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv0.gameValue = __b3.sun.uv0
//! remixfx param.uv1 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv1.gameValue = __b3.sun.uv1
//! remixfx param.uv2 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv2.gameValue = __b3.sun.uv2
//! remixfx param.uv3 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv3.gameValue = __b3.sun.uv3
//! remixfx param.uv4 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv4.gameValue = __b3.sun.uv4
//! remixfx param.uv5 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv5.gameValue = __b3.sun.uv5
//! remixfx param.uv6 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv6.gameValue = __b3.sun.uv6
//! remixfx param.uv7 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv7.gameValue = __b3.sun.uv7
//! remixfx param.uv8 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv8.gameValue = __b3.sun.uv8
//! remixfx param.uv9 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv9.gameValue = __b3.sun.uv9
//! remixfx param.uv10 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv10.gameValue = __b3.sun.uv10
//! remixfx param.uv11 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv11.gameValue = __b3.sun.uv11
//! remixfx param.uv12 = float4 0 0 0 0 [-1..2] step 0.001
//! remixfx param.uv12.gameValue = __b3.sun.uv12
//! remixfx param.rgb0 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb0.gameValue = __b3.sun.rgb0
//! remixfx param.rgb1 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb1.gameValue = __b3.sun.rgb1
//! remixfx param.rgb2 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb2.gameValue = __b3.sun.rgb2
//! remixfx param.rgb3 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb3.gameValue = __b3.sun.rgb3
//! remixfx param.rgb4 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb4.gameValue = __b3.sun.rgb4
//! remixfx param.rgb5 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb5.gameValue = __b3.sun.rgb5
//! remixfx param.rgb6 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb6.gameValue = __b3.sun.rgb6
//! remixfx param.rgb7 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb7.gameValue = __b3.sun.rgb7
//! remixfx param.rgb8 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb8.gameValue = __b3.sun.rgb8
//! remixfx param.rgb9 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb9.gameValue = __b3.sun.rgb9
//! remixfx param.rgb10 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb10.gameValue = __b3.sun.rgb10
//! remixfx param.rgb11 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb11.gameValue = __b3.sun.rgb11
//! remixfx param.rgb12 = float4 0 0 0 0 [0..1] step 0.001
//! remixfx param.rgb12.gameValue = __b3.sun.rgb12

static const uint kOn = 0u;
static const uint kTest = 1u;
static const uint kSheet = 2u;       // 4: u0, v0, su, sv
static const uint kBox = 6u;         // 4: NDC x0, y0, x1, y1 (+y up)
static const uint kCount = 10u;
static const uint kFrameScale = 11u;
static const uint kStrength = 12u;
static const uint kRect = 13u;       // 13 x 4: NDC x0, y0, x1, y1 (+y up)
static const uint kUv = 65u;         // 13 x 4: u0, v0, u1, v1 in the route's sheet
static const uint kRgb = 117u;       // 13 x 4: vertex colour (GS bytes / 255), w unused
static const uint kMaxSprites = 13u;

//! remixfx texture.sheet.file   = sun_corona_atlas.png
//! remixfx texture.sheet.srgb   = false
//! remixfx texture.sheet.repeat = false
//! remixfx texture.occ = rgba16f size 1 1

//! remixfx pass.occ       = entry occMain       over occ    write occ
//! remixfx pass.composite = entry compositeMain over output read sheet read occ write output

#include "remixfx_bindings.slangh"

REMIXFX_READ(REMIXFX_TEX_sheet) Sampler2D<float4>   Sheet;
REMIXFX_READ(REMIXFX_TEX_occ)   Texture2D<float4>   Occ;
REMIXFX_WRITE(REMIXFX_TEX_occ)  RWTexture2D<float4> OccOut;

bool active() { return remixFxParamBool(kOn) && remixFxParamInt(kCount) > 0; }

// OcclusionTest: the share of the box round the sun that is open sky (32 x 32 depth samples; the game: its Z draws
// through a projection onto the box, then the mip chain's 1 x 1 level). No test (or no depth): 1.
[shader("compute")]
[numthreads(1, 1, 1)]
void occMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel != 0u)) return;
  float share = 1.0f;
  if (active() && remixFxParamBool(kTest) && remixFxHasInput(REMIXFX_INPUT_LINEAR_DEPTH)) {
    const float4 b = remixFxParam4(kBox);
    const float miss = abs(remixFxFrame.linearDepthMissValue);
    uint sky = 0u;
    for (uint j = 0u; j < 32u; ++j)
      for (uint i = 0u; i < 32u; ++i) {
        const float2 ndc = lerp(b.xy, b.zw, (float2(i, j) + 0.5f) / 32.0f);
        const float2 uv = saturate(float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f));
        const float z = abs(remixFxLoadLinearDepth(uv));
        sky += (miss > 0.0f && z >= miss * 0.999f) || !isfinite(z) ? 1u : 0u;
      }
    share = float(sky) / 1024.0f;
  }
  OccOut[pixel] = float4(share, share, share, 1.0f);
}

// The sprites added to the frame: each min(sheet x colour x 255 / 128, 1) x the sky share
[shader("compute")]
[numthreads(8, 8, 1)]
void compositeMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 src = InputColor.SampleLevel(uv, 0.0f);
  if (!active()) {
    OutputColor[pixel] = src;
    return;
  }
  const float scale = remixFxParam(kFrameScale);
  const float a = Occ.Load(int3(0, 0, 0)).r * remixFxParam(kStrength);
  const float4 sheet = remixFxParam4(kSheet);
  uint aw, ah;
  Sheet.GetDimensions(aw, ah);
  // a texel's half inside the route's own sheet: the bilinear taps never reach the next sheet in the atlas
  const float2 inset = 0.5f / max(sheet.zw * float2(aw, ah), 1.0f);
  const float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
  float3 add = 0.0f;
  const uint n = min(uint(max(remixFxParamInt(kCount), 0)), kMaxSprites);
  for (uint k = 0u; k < n; ++k) {
    const float4 r = remixFxParam4(kRect + 4u * k);
    const float2 t = (ndc - r.xy) / (r.zw - r.xy);
    if (any(t < 0.0f) || any(t > 1.0f) || any(!isfinite(t))) continue;
    const float4 q = remixFxParam4(kUv + 4u * k);
    const float2 su = clamp(lerp(q.xy, q.zw, t), inset, 1.0f - inset);
    const float3 texel = Sheet.SampleLevel(sheet.xy + su * sheet.zw, 0.0f).rgb;
    add += min(texel * remixFxParam3(kRgb + 4u * k) * (255.0f / 128.0f), 1.0f);
  }
  OutputColor[pixel] = float4((src.rgb * scale + add * a) / scale, src.a);
}
