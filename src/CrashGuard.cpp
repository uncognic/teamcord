#include "CrashGuard.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cstdio>
#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#else
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define TC_HAVE_BACKTRACE 1
#endif
#endif

namespace tc::crashguard {

namespace {

QString folder;
QString crashedBefore;
// made ahead of time: nothing can be allocated safely once it's crashing
char dumpPath[1024] = {};

QString marker()
{
    return folder + QStringLiteral("/running");
}

#ifdef Q_OS_WIN
LONG WINAPI onCrash(EXCEPTION_POINTERS *info)
{
    HANDLE file = CreateFileA(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION ex {};
        ex.ThreadId = GetCurrentThreadId();
        ex.ExceptionPointers = info;
        ex.ClientPointers = FALSE;
        // the stacks and what they point at, enough to see where, small enough to send
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory), &ex, nullptr, nullptr);
        CloseHandle(file);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#else
void onSignal(int sig)
{
    const int fd = open(dumpPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const char *head = "teamcord crashed, signal ";
        write(fd, head, strlen(head));
        char num[8];
        int n = 0;
        for (int s = sig; s > 0 && n < 7; s /= 10)
            num[n++] = char('0' + s % 10);
        while (n > 0)
            write(fd, &num[--n], 1);
        write(fd, "\n", 1);
#ifdef TC_HAVE_BACKTRACE
        void *frames[64];
        const int count = backtrace(frames, 64);
        backtrace_symbols_fd(frames, count, fd);
#endif
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}
#endif

} // namespace

void install(const QString &dir)
{
    folder = dir;
    QDir().mkpath(folder);
    // still there from last time: it never got to say it was done
    if (QFile::exists(marker())) {
        QFile m(marker());
        if (m.open(QIODevice::ReadOnly))
            crashedBefore = QString::fromUtf8(m.readAll()).trimmed();
        if (crashedBefore.isEmpty() || !QFileInfo::exists(crashedBefore))
            crashedBefore = folder; // killed, or nothing written: the folder at least
    }
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
#ifdef Q_OS_WIN
    const QString path = QDir::toNativeSeparators(folder + QStringLiteral("/crash-%1.dmp").arg(stamp));
#else
    const QString path = folder + QStringLiteral("/crash-%1.txt").arg(stamp);
#endif
    qstrncpy(dumpPath, QFile::encodeName(path).constData(), sizeof dumpPath);
    QFile m(marker());
    if (m.open(QIODevice::WriteOnly | QIODevice::Truncate))
        m.write(path.toUtf8());
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter(onCrash);
#else
    for (int sig : { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL })
        signal(sig, onSignal);
#endif
    // old dumps don't pile up: the newest five stay
    QDir d(folder);
    const QStringList old = d.entryList({ QStringLiteral("crash-*") }, QDir::Files, QDir::Time);
    for (qsizetype i = 5; i < old.size(); ++i)
        d.remove(old.at(i));
}

void cleanExit()
{
    QFile::remove(marker());
}

QString previousCrash()
{
    return crashedBefore;
}

} // namespace tc::crashguard
