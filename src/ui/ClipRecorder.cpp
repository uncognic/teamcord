#include "ui/ClipRecorder.h"

namespace tc {

namespace {
ClipRecorder *current = nullptr;
}

ClipRecorder *ClipRecorder::instance()
{
    return current;
}

void ClipRecorder::setInstance(ClipRecorder *recorder)
{
    current = recorder;
}

} // namespace tc
