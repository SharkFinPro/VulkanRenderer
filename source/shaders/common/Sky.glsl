// The engine's sky: the gradient, its diffuse irradiance, and the constant that
// puts the two on one scale.
//
// **These are one unit.** The SH coefficients are the order-2 projection of the
// gradient below, and the normalisation is derived from it as well, so changing
// any colour or the falloff exponent invalidates both of the others. They live
// in one file for that reason -- the numbers used to sit in a Python script that
// carried its own copy of the gradient, which is a silent way to project a sky
// nobody draws.
//
// `skyRadiance()` in PBR.glsl evaluates the gradient from these constants; it
// stays there because it needs `toLinear`. `sky.rmiss` calls the same function,
// so what a surface reflects and what is drawn behind it cannot drift apart.

#ifndef VKE_SKY_GLSL
#define VKE_SKY_GLSL

const vec3 SKY_HORIZON_COLOUR = vec3(230, 242, 255) / 255.0;
const vec3 SKY_ZENITH_COLOUR  = vec3( 30, 125, 200) / 255.0;

// The horizon band falls off steeply. No second-order SH can represent this at
// all, which is why the reflection path evaluates the gradient directly at the
// sharp end rather than reading it out of the coefficients below.
const float SKY_HORIZON_FALLOFF = 6.0;

// Diffuse irradiance from that sky, as nine spherical harmonic coefficients.
// Irradiance is a cosine convolution of the environment, and that kernel has
// almost no energy above the second band, so nine vec3s reconstruct it to within
// a couple of percent -- no cubemap, no convolution pass, and identical results
// in the rasterised and ray traced paths.
//
// Compile-time constants rather than a runtime projection: making them uniform
// data would cost a binding in both render paths to carry nine numbers that
// never change while the program runs.
//
// Normalised so the average over the sphere is 1, which is what lets a light's
// `ambient` scalar mean the same thing regardless of the sky.
//
// **To re-derive after changing the gradient:** project `skyRadiance` onto the
// first nine real SH basis functions over the sphere (a few thousand Fibonacci
// samples is ample), then scale so the reconstruction averages 1. The gradient
// models real ground below the horizon -- invisible to the camera, very visible
// in irradiance -- so integrate the full sphere, not the upper hemisphere.
const vec3 SKY_SH[9] = vec3[9](
  vec3( 0.503056,  0.990828,  1.891254),
  vec3( 0.012478,  0.467308,  1.310268),
  vec3(-0.000043, -0.000049, -0.000054),
  vec3( 0.000046,  0.000051,  0.000058),
  vec3(-0.000000,  0.000000,  0.000001),
  vec3(-0.000000,  0.000000,  0.000000),
  vec3( 0.221934,  0.212417,  0.172327),
  vec3( 0.000005,  0.000006,  0.000006),
  vec3( 0.384595,  0.368134,  0.298723)
);

// Puts the raw gradient on the average-1 scale the coefficients above use.
// Without it the sharp and blurry ends of a reflection disagree in level, and
// roughness reads as a brightness change rather than as a blur.
//
// **To re-derive:** the reciprocal of the gradient's luminance averaged over the
// sphere. For a function of |y| alone that is just its mean over y in [-1, 1].
const float SKY_RADIANCE_NORMALISATION = 2.796904;

// Ramamoorthi and Hanrahan's closed form for irradiance from an SH-projected
// environment.
vec3 skyIrradiance(vec3 n)
{
  const float c1 = 0.429043;
  const float c2 = 0.511664;
  const float c3 = 0.743125;
  const float c4 = 0.886227;
  const float c5 = 0.247708;

  return max(vec3(0.0),
      c1 * SKY_SH[8] * (n.x * n.x - n.y * n.y)
    + c3 * SKY_SH[6] * n.z * n.z
    + c4 * SKY_SH[0]
    - c5 * SKY_SH[6]
    + 2.0 * c1 * (SKY_SH[4] * n.x * n.y + SKY_SH[7] * n.x * n.z + SKY_SH[5] * n.y * n.z)
    + 2.0 * c2 * (SKY_SH[3] * n.x + SKY_SH[1] * n.y + SKY_SH[2] * n.z));
}

#endif
