// win_factory.h - makes the real Windows implementations of the interfaces in platform.h. (Windows only.)
#pragma once
#include <memory>

#include "platform.h"

namespace pal {

std::unique_ptr<WinApi> make_winapi();
// Must be called on the thread that will use it (it starts COM on that thread).
std::unique_ptr<UiDriver> make_ui();
// Both of the above in one object; call it on the worker thread.
std::unique_ptr<Platform> make_platform();

}  // namespace pal
