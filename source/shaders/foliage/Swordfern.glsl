#ifndef VKE_SWORDFERN_GLSL
#define VKE_SWORDFERN_GLSL

// The sword fern's shape, shared by the raster vertex shader (Swordfern.vert) and the generator that writes its traced
// triangles (Swordfern.comp), so both paths pose the same geometry.

// Mirrors SwordfernPushConstant in SwordfernPipeline.cpp: 80 bytes
struct SwordfernParams {
  mat4 model;
  int frondLength;
  float pitch;
  float bendStrength;
  float time;
};

// Strip rows per unit of frond length; swordfern::rowsPerLength in Swordfern.h
const int SWORDFERN_ROWS_PER_LENGTH = 4;

const float SWORDFERN_YAW_DEGREES_PER_FROND = 65.0;
const float SWORDFERN_PITCH_DEGREES_PER_FROND = 2.5;
const float SWORDFERN_SWAY_DEGREES = 1.25;

struct FoliagePoint {
  vec3 worldPosition;
  vec2 texCoord;
};

// Vertex stripVertex of frond's triangle strip: vertex 2r is row r's left edge and 2r + 1 its right edge
FoliagePoint swordfernPoint(SwordfernParams fern, int stripVertex, int frond)
{
  const vec2 quadVertex = vec2(
    float(stripVertex % 2) - 0.5,
    float(stripVertex / 2) / float(SWORDFERN_ROWS_PER_LENGTH)
  );

  FoliagePoint point;
  point.texCoord = vec2(float(stripVertex % 2), 1.0 - quadVertex.y / float(fern.frondLength));

  const float yawRadians = radians(SWORDFERN_YAW_DEGREES_PER_FROND * float(frond));
  float pitchRadians = radians(fern.pitch - float(frond) * SWORDFERN_PITCH_DEGREES_PER_FROND);

  // Sway, out of phase between fronds and growing toward the tip
  pitchRadians += radians(sin(fern.time + float((frond * 2) % 5)) * quadVertex.y * SWORDFERN_SWAY_DEGREES);

  const vec2 yawTrig = vec2(cos(yawRadians), sin(yawRadians));

  // The frond arches further along its length
  const float bendPitchRadians = pitchRadians + quadVertex.y * fern.bendStrength;
  const vec2 bendPitchTrig = vec2(cos(bendPitchRadians), sin(bendPitchRadians));

  const vec3 position = vec3(
    yawTrig.x * -quadVertex.x + bendPitchTrig.x * quadVertex.y * yawTrig.y,
    bendPitchTrig.y * quadVertex.y,
    yawTrig.y * quadVertex.x + bendPitchTrig.x * quadVertex.y * yawTrig.x
  );

  point.worldPosition = (fern.model * vec4(position, 1.0)).xyz;

  return point;
}

#endif
