/*
 * This file is not part of ReShade, it belongs to vkBasalt.
 */

#pragma once

#include <stdexcept>

// A broken shader must not terminate the game, so throw an exception instead
#undef assert
#define assert(condition) ((condition) ? void() : throw std::logic_error("the shader compiler failed at " #condition))
