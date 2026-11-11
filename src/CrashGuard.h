#pragma once

#include <QString>

namespace tc::crashguard {

// from the start of main: a crash leaves a minidump (windows) or a backtrace (linux) in dir, and
// the next start can tell the last one didn't end well
void install(const QString &dir);
// main is returning normally
void cleanExit();
// the run before this one crashed or was killed: what it left (a dump or trace file), or empty
QString previousCrash();

} // namespace tc::crashguard
