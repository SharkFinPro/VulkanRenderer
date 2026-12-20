// Mirrored in C++ by renderingManager/Exposure.h (the headless check "exposure" reads the defines)
#define EXPOSURE_HISTOGRAM_BINS 256
#define EXPOSURE_MIN_LOG_LUMINANCE -12.0
#define EXPOSURE_MAX_LOG_LUMINANCE 12.0
#define EXPOSURE_MIDDLE_GREY 0.18

// Bin 0 holds the pixels outside the range or without light; the others split the log2 range evenly
uint luminanceBin(float luminance)
{
  // Also catches NaN
  if (!(luminance > 0.0))
  {
    return 0u;
  }

  float logLuminance = log2(luminance);

  if (logLuminance < EXPOSURE_MIN_LOG_LUMINANCE)
  {
    return 0u;
  }

  float t = clamp((logLuminance - EXPOSURE_MIN_LOG_LUMINANCE) / (EXPOSURE_MAX_LOG_LUMINANCE - EXPOSURE_MIN_LOG_LUMINANCE),
                  0.0, 1.0);

  return 1u + min(uint(t * float(EXPOSURE_HISTOGRAM_BINS - 1)), uint(EXPOSURE_HISTOGRAM_BINS - 2));
}

float binCenterLogLuminance(uint bin)
{
  return EXPOSURE_MIN_LOG_LUMINANCE + (float(bin) - 0.5) / float(EXPOSURE_HISTOGRAM_BINS - 1)
    * (EXPOSURE_MAX_LOG_LUMINANCE - EXPOSURE_MIN_LOG_LUMINANCE);
}

float adaptLogLuminance(float current, float target, float deltaSeconds, float brightenSpeed, float darkenSpeed)
{
  if (!(deltaSeconds > 0.0))
  {
    return current;
  }

  float speed = target > current ? brightenSpeed : darkenSpeed;

  return current + (target - current) * (1.0 - exp(-deltaSeconds * speed));
}

float automaticExposureEv(float adaptedLogLuminance, float compensationEv, float minEv, float maxEv)
{
  return clamp(log2(EXPOSURE_MIDDLE_GREY) - adaptedLogLuminance + compensationEv, minEv, maxEv);
}
