/*=============================================================================
	EXMacModule.cpp: the fork's render device class in OldUnreal's statically
	linked macOS apps (src/native/common/MacStaticModule.h). Compiled only by the
	macOS branch of scripts/build-xopengl.sh; empty elsewhere.
=============================================================================*/
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include "XOpenGLDrv.h"
#include "XOpenGL.h"
#include "MacStaticModule.h"

MAC_MODULE_CLASS(UXOpenGLRenderDevice)
