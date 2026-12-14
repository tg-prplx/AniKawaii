// Async poster cache: disk -> network -> JPEG -> rounded texture. Render thread API.
#pragma once
#include "gfx.h"
#include <string>
namespace images {
void init();
void shutdown();
void tick();                              // uploads finished pictures, evicts old ones
gfx::Tex* get(const std::string& path);   // null while loading
bool failed(const std::string& path);
int pending();
}
