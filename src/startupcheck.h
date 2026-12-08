#pragma once
#include "dshowcapture.h"
// Used only by --check-camera-startup. Never binds a real device.
Capture::DriverHooks startupCheckHooks();
