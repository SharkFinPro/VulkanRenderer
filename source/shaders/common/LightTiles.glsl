// Which lights can reach each part of a view's screen: the layout, the tile test and the depth bin of
// lighting/lights/LightTiles.h, which describes the scheme (headless test lightTiles). One view's words start at a base
// the includer gives. It defines VKE_LIGHT_TILE_SET before the include; the buffer is binding 0 of that set (or
// VKE_LIGHT_TILE_BINDING), read only unless VKE_LIGHT_TILE_ACCESS is defined to something else. The lightTiles test
// compiles this file as C++, with VKE_LIGHT_TILES_CPP defined and the words declared by itself, so float literals carry
// an f.

const uint lightTileSize = 32u;
const uint lightDepthBins = 64u;

const uint lightTilesX = 0u;
const uint lightTilesY = 1u;
const uint lightTileWords = 2u;
const uint lightPointCount = 3u;
const uint lightSpotCount = 4u;
const uint lightRangelessPointCount = 5u;
const uint lightRangelessSpotCount = 6u;
const uint lightOrderOffset = 7u;
const uint lightRangelessOffset = 8u;
const uint lightRecordOffset = 9u;
const uint lightMaskOffset = 10u;
const uint lightViewWidth = 11u;
const uint lightViewHeight = 12u;
const uint lightDepthScale = 13u;
const uint lightDepthBias = 14u;
const uint lightDepthPlane = 16u;
const uint lightProjection = 20u;
const uint lightBinOffset = 24u;
const uint lightBinWords = 2u;
const uint lightRecordWords = 8u;

const float lightConeSlack = 1e-6;

#ifndef VKE_LIGHT_TILES_CPP
#ifndef VKE_LIGHT_TILE_ACCESS
#define VKE_LIGHT_TILE_ACCESS readonly
#endif
#ifndef VKE_LIGHT_TILE_BINDING
#define VKE_LIGHT_TILE_BINDING 0
#endif

layout(std430, set = VKE_LIGHT_TILE_SET, binding = VKE_LIGHT_TILE_BINDING) VKE_LIGHT_TILE_ACCESS buffer LightTiles {
  uint lightTiles[];
};

#define VKE_INOUT(type) inout type
#else
#define VKE_INOUT(type) type&
#endif

float lightTileFloat(uint word)
{
  return uintBitsToFloat(lightTiles[word]);
}

// The view depth of a world position
float lightViewDepth(uint base, vec3 position)
{
  const uint at = base + lightDepthPlane;

  return dot(vec4(lightTileFloat(at), lightTileFloat(at + 1u), lightTileFloat(at + 2u), lightTileFloat(at + 3u)),
             vec4(position, 1.0f));
}

uint lightDepthBin(uint base, float depth)
{
  const float bin = floor(log(max(depth, 1e-30f)) * lightTileFloat(base + lightDepthScale)
                          + lightTileFloat(base + lightDepthBias));

  return uint(clamp(bin, 0.0f, float(lightDepthBins - 1u)));
}

// The first and last ordered index a fragment in this bin walks, the first past the last when there are none
uvec2 lightBinRange(uint base, uint bin, bool spot)
{
  const uint at = base + lightBinOffset + ((spot ? lightDepthBins : 0u) + bin) * lightBinWords;

  return uvec2(lightTiles[at], lightTiles[at + 1u]);
}

// Where the mask of the tile of a pixel starts
uint lightTileMask(uint base, uvec2 pixel)
{
  const uvec2 tile = pixel / lightTileSize;

  return base + lightTiles[base + lightMaskOffset]
    + (tile.y * lightTiles[base + lightTilesX] + tile.x) * lightTiles[base + lightTileWords];
}

// The bits of mask word `word` that lie in the range, which is not empty and reaches into the word. A fragment walks
// these words from range.x / 32 to range.y / 32; bit b of word w is ordered light 32 w + b.
uint lightMaskBits(uint mask, uint word, uvec2 range)
{
  uint bits = lightTiles[mask + word];

  if (word == range.x / 32u)
  {
    bits &= ~0u << (range.x % 32u);
  }

  if (word == range.y / 32u)
  {
    bits &= ~0u >> (31u - range.y % 32u);
  }

  return bits;
}

// The slot, in its type's light buffer, of an ordered light
uint lightSlot(uint base, uint ordered)
{
  return lightTiles[base + lightTiles[base + lightOrderOffset] + ordered];
}

// The slot of a light with no range, which every fragment walks: the point lights' from 0, then the spot lights'
uint lightRangelessSlot(uint base, uint index)
{
  return lightTiles[base + lightTiles[base + lightRangelessOffset] + index];
}

vec3 lightTileRay(vec2 pixel, vec2 extent, vec4 projection)
{
  const vec2 ndc = pixel / extent * 2.0f - 1.0f;

  return normalize(vec3((ndc.x + projection.z) / projection.x, (ndc.y + projection.w) / projection.y, -1.0f));
}

// The pixel a view space direction from the eye is seen through, lightTileRay the other way round, for a shader that
// shades points that are no fragment's. The direction points into the view (z below 0).
uvec2 lightTilePixel(uint base, vec3 direction)
{
  const uint at = base + lightProjection;
  const vec2 scale = vec2(lightTileFloat(at), lightTileFloat(at + 1u));
  const vec2 offset = vec2(lightTileFloat(at + 2u), lightTileFloat(at + 3u));
  const vec2 ndc = scale * vec2(direction.x, direction.y) / -direction.z - offset;
  const vec2 extent = vec2(lightTiles[base + lightViewWidth], lightTiles[base + lightViewHeight]);

  return uvec2(max((ndc * 0.5f + 0.5f) * extent, vec2(0.0f)));
}

struct LightTileCone {
  vec3 axis;
  float cosine;
  float sine;
};

// The cone around a tile's rays, the tile cut to the view at the right and bottom, a pixel wider on each side as the
// lights' rectangles are
LightTileCone lightTileCone(uint base, uvec2 tile)
{
  const vec2 extent = vec2(lightTiles[base + lightViewWidth], lightTiles[base + lightViewHeight]);
  const uint at = base + lightProjection;
  const vec4 projection = vec4(lightTileFloat(at), lightTileFloat(at + 1u), lightTileFloat(at + 2u),
                               lightTileFloat(at + 3u));
  const vec2 corner = vec2(tile * lightTileSize);
  const vec2 low = corner - 1.0f;
  const vec2 high = min(corner + float(lightTileSize), extent) + 1.0f;
  const vec3 a = lightTileRay(low, extent, projection);
  const vec3 b = lightTileRay(vec2(high.x, low.y), extent, projection);
  const vec3 c = lightTileRay(vec2(low.x, high.y), extent, projection);
  const vec3 d = lightTileRay(high, extent, projection);

  LightTileCone cone;
  cone.axis = normalize(a + b + c + d);
  cone.cosine = min(min(dot(cone.axis, a), dot(cone.axis, b)), min(dot(cone.axis, c), dot(cone.axis, d)));
  // The sine by the cross product, which stays accurate for the narrowest tiles
  cone.sine = max(max(length(cross(cone.axis, a)), length(cross(cone.axis, b))),
                  max(length(cross(cone.axis, c)), length(cross(cone.axis, d))));

  return cone;
}

// Whether the tile is in an ordered light's rectangle of tiles
bool lightInTile(uint base, uint ordered, uvec2 tile)
{
  const uint at = base + lightTiles[base + lightRecordOffset] + ordered * lightRecordWords;
  const uint least = lightTiles[at];
  const uint most = lightTiles[at + 1u];

  return (least & 0xffffu) <= tile.x && (least >> 16) <= tile.y && (most & 0xffffu) >= tile.x && (most >> 16) >= tile.y;
}

// Whether the cone from the eye around an ordered light's sphere meets the tile's
bool lightInCone(uint base, uint ordered, LightTileCone tile)
{
  const uint at = base + lightTiles[base + lightRecordOffset] + ordered * lightRecordWords + 2u;
  // A tile cone of a right angle or more (a very wide view) does not bound the tile: its rectangle alone decides
  if (tile.cosine <= 0.0f)
  {
    return true;
  }

  const vec3 direction = vec3(lightTileFloat(at), lightTileFloat(at + 1u), lightTileFloat(at + 2u));

  return dot(direction, tile.axis) >=
         lightTileFloat(at + 3u) * tile.cosine - lightTileFloat(at + 4u) * tile.sine - lightConeSlack;
}

// The mask word `word` of a tile, whose cone is `cone`: a bit for each of the word's 32 ordered lights that could reach
// a point of the tile
uint lightMaskWord(uint base, uvec2 tile, uint word, LightTileCone cone)
{
  const uint first = word * 32u;
  const uint lights = lightTiles[base + lightPointCount] + lightTiles[base + lightSpotCount];
  uint bits = 0u;

  for (uint i = first; i < min(first + 32u, lights); ++i)
  {
    if (lightInTile(base, i, tile) && lightInCone(base, i, cone))
    {
      bits |= 1u << (i - first);
    }
  }

  return bits;
}

// The walk of one type's lights for a fragment: those with no range, then the ordered lights whose bits are set in the
// pixel's tile mask within its depth bin. walkLightTile (LightTiles.h) is the ordered part on the CPU.
struct LightWalk {
  uint base;
  uint rangeless; // The next of the lights with no range, and their end
  uint rangelessEnd;
  uint mask;
  uvec2 range; // The first and last ordered index
  uint word;   // The next mask word
  uint bits;   // The bits not yet walked of the word before it
};

// pixel is clamped to the view, which a helper invocation can lie outside of
LightWalk startLightWalk(uint base, uvec2 pixel, float depth, bool spot)
{
  LightWalk walk;
  walk.base = base;
  walk.rangeless = spot ? lightTiles[base + lightRangelessPointCount] : 0u;
  walk.rangelessEnd =
    walk.rangeless + lightTiles[base + (spot ? lightRangelessSpotCount : lightRangelessPointCount)];
  const uvec2 last = uvec2(lightTiles[base + lightViewWidth], lightTiles[base + lightViewHeight]) - 1u;
  walk.mask = lightTileMask(base, min(pixel, last));
  walk.range = lightBinRange(base, lightDepthBin(base, depth), spot);
  walk.word = walk.range.x / 32u;
  walk.bits = 0u;

  return walk;
}

// The next light's slot in its type's buffer, or -1 when there is none left. An empty bin's range starts past its end,
// so no word of it is read.
int nextLight(VKE_INOUT(LightWalk) walk)
{
  if (walk.rangeless < walk.rangelessEnd)
  {
    return int(lightRangelessSlot(walk.base, walk.rangeless++));
  }

  while (walk.bits == 0u)
  {
    if (walk.word > walk.range.y / 32u)
    {
      return -1;
    }

    walk.bits = lightMaskBits(walk.mask, walk.word, walk.range);
    walk.word++;
  }

  const uint ordered = (walk.word - 1u) * 32u + uint(findLSB(walk.bits));
  walk.bits &= walk.bits - 1u;

  return int(lightSlot(walk.base, ordered));
}
