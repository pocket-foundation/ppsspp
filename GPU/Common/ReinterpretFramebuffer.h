#pragma once

#include "Common/GPU/ShaderWriter.h"
#include "GPU/ge_constants.h"
#include "GPU/Common/Draw2D.h"

// fill: no source, but the raw 16-bit values of the even and the odd columns in texSize, and render pixels in v_texcoord.x.
Draw2DPipelineInfo GenerateReinterpretFragmentShader(ShaderWriter &writer, GEBufferFormat from, GEBufferFormat to, bool fill = false);
