#pragma once

#include "Logic.h"

#include <cstdint>
#include <string>

namespace UBEComp::AutoConvert {
    using Logic::kConverterVersion;  // shared with the CLI prebuild (Pipeline)

    // kDataLoaded, after ArmorSelect::Install: registers Request and starts the worker (no file I/O here).
    void Install();
    // True when the GT Softbody BodySlide profile and both built body variants are present in Data.
    bool SoftbodyTargeting();
    // ArmorSelect's stage-4 callback, possibly on a loader thread: queues one job per project key.
    void Request(const std::string& normalizedMesh, RE::TESObjectARMO* armor);
}
