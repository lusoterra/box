#include "applog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QtMessageHandler>

#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__unix__) || defined(__APPLE__)
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#ifdef BOX_HAVE_LIBUNWIND
#include <libunwind.h>
#endif
#endif
#if defined(__has_include)
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define BOX_HAVE_BACKTRACE 1
#endif
#endif

namespace {
QMutex g_lock;
QFile g_file;
QString g_path;
qint64 g_maxBytes = 0;
int g_backups = 0;
qint64 g_size = 0; // bytes written to the current generation

#if defined(__unix__) || defined(__APPLE__)
int g_crashFd = -1;
// Full /proc/self/maps goes to its own side file: it is ~1500 lines and
// made the main crash report look like unreadable noise.
int g_mapsFd = -1;
char g_mapsPath[512] = {0};
// Fault handlers run on this stack, so a stack overflow still reports.
char g_altStack[64 * 1024];

int crashOutFd() { return g_crashFd >= 0 ? g_crashFd : STDERR_FILENO; }

void crashWriteRaw(int fd, const char *data, size_t len) {
    if (fd >= 0 && data && len)
        (void)!::write(fd, data, len);
}

// Report text goes to the crash log and stderr (a terminal run sees it).
void crashText(const char *text) {
    if (!text)
        return;
    const size_t len = std::strlen(text);
    crashWriteRaw(g_crashFd >= 0 ? g_crashFd : STDERR_FILENO, text, len);
    if (g_crashFd >= 0)
        crashWriteRaw(STDERR_FILENO, text, len);
}

void crashPrintf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0)
        crashText(buf);
}

const char *signalName(int sig) {
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    case SIGABRT:
        return "SIGABRT";
    default:
        return "unknown";
    }
}

char hexValue(char c) {
    if (c >= '0' && c <= '9')
        return static_cast<char>(c - '0');
    if (c >= 'a' && c <= 'f')
        return static_cast<char>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return static_cast<char>(c - 'A' + 10);
    return -1;
}

uintptr_t readHex(const char **p) {
    uintptr_t value = 0;
    char digit = 0;
    while ((digit = hexValue(**p)) >= 0) {
        value = (value << 4) | static_cast<uintptr_t>(digit);
        ++*p;
    }
    return value;
}

struct CrashRange {
    uintptr_t lo = 0;
    uintptr_t hi = 0;
    bool exec = false;
    char path[160] = {0};
};
CrashRange g_crashRanges[2048];
int g_crashRangeCount = 0;
uintptr_t g_crashStackLo = 0;
uintptr_t g_crashStackHi = 0;
char g_mapsText[512 * 1024];
ssize_t g_mapsLen = 0;

int rangeIndex(uintptr_t addr) {
    for (int i = 0; i < g_crashRangeCount; ++i) {
        if (addr >= g_crashRanges[i].lo && addr < g_crashRanges[i].hi)
            return i;
    }
    return -1;
}

// Only executable mappings count as plausible code addresses (used by the
// frame-pointer walk and the raw stack scan to reject heap/data noise).
int execRangeIndex(uintptr_t addr) {
    for (int i = 0; i < g_crashRangeCount; ++i) {
        if (g_crashRanges[i].exec && addr >= g_crashRanges[i].lo &&
            addr < g_crashRanges[i].hi)
            return i;
    }
    return -1;
}

// One frame line: raw address + mapping-relative offset (addr2line ready)
// + the nearest exported symbol when dladdr can name it.
void writeAddress(int *index, uintptr_t addr, const char *tag) {
    crashPrintf("#%-2d 0x%016llx", (*index)++, static_cast<unsigned long long>(addr));
    // dladdr gives the module's load base, so the printed offset is the
    // ELF-relative address addr2line expects (mapping starts are segment
    // vaddrs and produced offsets that never resolved).
    Dl_info info{};
    const bool haveModule =
        ::dladdr(reinterpret_cast<void *>(addr), &info) != 0 &&
        info.dli_fname && info.dli_fbase;
    if (haveModule) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(info.dli_fbase);
        crashPrintf(" %s+0x%llx", info.dli_fname,
                    static_cast<unsigned long long>(
                        addr >= base ? addr - base : addr));
    } else {
        const int r = rangeIndex(addr);
        if (r >= 0)
            crashPrintf(" %s+0x%llx", g_crashRanges[r].path,
                        static_cast<unsigned long long>(
                            addr - g_crashRanges[r].lo));
    }
    if (tag && *tag)
        crashPrintf(" [%s]", tag);
    if (haveModule && info.dli_sname) {
        crashPrintf(" %s+0x%llx", info.dli_sname,
                    static_cast<unsigned long long>(
                        addr - reinterpret_cast<uintptr_t>(info.dli_saddr)));
    }
    crashText("\n");
}

// /proc/self/maps supplies the executable ranges used to filter stack
// pointers and the faulting thread's stack bounds. It is written at the
// END of the report so the interesting frames are first.
void loadRanges(uintptr_t sp) {
    g_mapsLen = 0;
    const int fd = ::open("/proc/self/maps", O_RDONLY);
    if (fd >= 0) {
        while (g_mapsLen < static_cast<ssize_t>(sizeof(g_mapsText)) - 1) {
            const ssize_t n =
                ::read(fd, g_mapsText + g_mapsLen,
                       sizeof(g_mapsText) - 1 - static_cast<size_t>(g_mapsLen));
            if (n <= 0)
                break;
            g_mapsLen += n;
        }
        ::close(fd);
    }
    g_mapsText[g_mapsLen] = '\0';
    g_crashRangeCount = 0;
    g_crashStackLo = g_crashStackHi = 0;
    if (g_mapsLen <= 0)
        return;
    char *line = g_mapsText;
    while (*line) {
        char *nl = std::strchr(line, '\n');
        if (nl)
            *nl = '\0';
        const char *p = line;
        const uintptr_t lo = readHex(&p);
        if (*p == '-') {
            ++p;
            const uintptr_t hi = readHex(&p);
            while (*p == ' ')
                ++p;
            const char *perms = p; // rwxp
            while (*p && *p != ' ')
                ++p;
            // offset, dev and inode
            for (int field = 0; field < 3; ++field) {
                while (*p == ' ')
                    ++p;
                while (*p && *p != ' ')
                    ++p;
            }
            while (*p == ' ')
                ++p;
            const char *path = *p ? p : "";
            const bool stack = std::strstr(path, "[stack]") != nullptr;
            if (stack && sp >= lo && sp < hi) {
                g_crashStackLo = lo;
                g_crashStackHi = hi;
            }
            // Only executable mappings (plus the stack) take part in the
            // address -> module lookups; a full map fills 1000+ entries.
            if ((perms[2] == 'x' || stack) && g_crashRangeCount <
                    static_cast<int>(sizeof(g_crashRanges) /
                                     sizeof(g_crashRanges[0]))) {
                CrashRange &r = g_crashRanges[g_crashRangeCount++];
                r.lo = lo;
                r.hi = hi;
                r.exec = perms[2] == 'x';
                std::strncpy(r.path, path, sizeof(r.path) - 1);
                r.path[sizeof(r.path) - 1] = '\0';
            }
        }
        if (!nl)
            break;
        line = nl + 1;
    }
}

void writeMaps() {
    if (g_mapsLen <= 0) {
        crashText("--- maps unavailable ---\n");
        return;
    }
    // loadRanges() split the buffer on NULs; restore the real line breaks.
    for (ssize_t i = 0; i < g_mapsLen; ++i) {
        if (g_mapsText[i] == '\0')
            g_mapsText[i] = '\n';
    }
    if (g_mapsFd >= 0) {
        static const char kMarker[] = "\n=== box crash maps ===\n";
        crashWriteRaw(g_mapsFd, kMarker, sizeof(kMarker) - 1);
        crashWriteRaw(g_mapsFd, g_mapsText, static_cast<size_t>(g_mapsLen));
        crashPrintf("--- maps: %s ---\n", g_mapsPath);
        return;
    }
    crashText("--- maps ---\n");
    crashWriteRaw(g_crashFd >= 0 ? g_crashFd : STDERR_FILENO, g_mapsText,
                  static_cast<size_t>(g_mapsLen));
    crashText("\n");
}

void writeRegisters(void *context) {
#if defined(__x86_64__)
    if (!context) {
        crashText("  (no ucontext)\n");
        return;
    }
    auto *uc = static_cast<ucontext_t *>(context);
    const greg_t *g = uc->uc_mcontext.gregs;
    crashPrintf("  RIP=%016llx RSP=%016llx RBP=%016llx\n",
                static_cast<unsigned long long>(g[REG_RIP]),
                static_cast<unsigned long long>(g[REG_RSP]),
                static_cast<unsigned long long>(g[REG_RBP]));
    crashPrintf("  RAX=%016llx RBX=%016llx RCX=%016llx RDX=%016llx\n",
                static_cast<unsigned long long>(g[REG_RAX]),
                static_cast<unsigned long long>(g[REG_RBX]),
                static_cast<unsigned long long>(g[REG_RCX]),
                static_cast<unsigned long long>(g[REG_RDX]));
    crashPrintf("  RSI=%016llx RDI=%016llx R8 =%016llx R9 =%016llx\n",
                static_cast<unsigned long long>(g[REG_RSI]),
                static_cast<unsigned long long>(g[REG_RDI]),
                static_cast<unsigned long long>(g[REG_R8]),
                static_cast<unsigned long long>(g[REG_R9]));
    crashPrintf("  R10=%016llx R11=%016llx R12=%016llx R13=%016llx\n",
                static_cast<unsigned long long>(g[REG_R10]),
                static_cast<unsigned long long>(g[REG_R11]),
                static_cast<unsigned long long>(g[REG_R12]),
                static_cast<unsigned long long>(g[REG_R13]));
    crashPrintf("  R14=%016llx R15=%016llx EFL=%016llx\n",
                static_cast<unsigned long long>(g[REG_R14]),
                static_cast<unsigned long long>(g[REG_R15]),
                static_cast<unsigned long long>(g[REG_EFL]));
    crashPrintf("  ERR=%016llx TRAPNO=%016llx CR2 =%016llx\n",
                static_cast<unsigned long long>(g[REG_ERR]),
                static_cast<unsigned long long>(g[REG_TRAPNO]),
                static_cast<unsigned long long>(g[REG_CR2]));
#elif defined(__aarch64__)
    if (!context) {
        crashText("  (no ucontext)\n");
        return;
    }
    auto *uc = static_cast<ucontext_t *>(context);
    crashPrintf("  PC=%016llx SP=%016llx FP=%016llx LR=%016llx\n",
                static_cast<unsigned long long>(uc->uc_mcontext.pc),
                static_cast<unsigned long long>(uc->uc_mcontext.sp),
                static_cast<unsigned long long>(uc->uc_mcontext.regs[29]),
                static_cast<unsigned long long>(uc->uc_mcontext.regs[30]));
#else
    (void)context;
    crashText("  (register dump not implemented on this CPU)\n");
#endif
}

// libunwind can start at the saved signal frame: this is the only path
// that reliably walks through the interrupted stack (backtrace() inside a
// handler often stops at the signal trampoline and reports the handler).
void unwindFromContext(void *context, int *index) {
#ifdef BOX_HAVE_LIBUNWIND
    if (!context)
        return;
    unw_cursor_t cursor;
    if (unw_init_local2(&cursor, static_cast<unw_context_t *>(context),
                        UNW_INIT_SIGNAL_FRAME) < 0)
        return;
    for (int i = 0; i < 64; ++i) {
        if (unw_step(&cursor) <= 0)
            break;
        unw_word_t ip = 0;
        if (unw_get_reg(&cursor, UNW_REG_IP, &ip) < 0 || ip == 0)
            break;
        writeAddress(index, static_cast<uintptr_t>(ip), "unwind");
    }
#else
    (void)context;
    (void)index;
#endif
}

void backtraceFallback(int *index) {
#ifdef BOX_HAVE_BACKTRACE
    void *frames[64];
    const int n = backtrace(frames, 64);
    for (int i = 0; i < n; ++i)
        writeAddress(index, reinterpret_cast<uintptr_t>(frames[i]), "bt");
#endif
}

// Frame-pointer chain from the interrupted context (works for our own
// -fno-omit-frame-pointer frames; stop when a return address is not code).
void walkFramePointers(uintptr_t bp, uintptr_t sp, int *index) {
    if (bp == 0 || g_crashStackHi == 0)
        return;
    for (int i = 0; i < 48; ++i) {
        if (bp < sp || bp % sizeof(uintptr_t) != 0 ||
            bp + 2 * sizeof(uintptr_t) > g_crashStackHi)
            break;
        const uintptr_t next = *reinterpret_cast<const uintptr_t *>(bp);
        const uintptr_t ret =
            *reinterpret_cast<const uintptr_t *>(bp + sizeof(uintptr_t));
        if (execRangeIndex(ret) < 0)
            break;
        writeAddress(index, ret, "frame");
        if (next <= bp)
            break;
        bp = next;
    }
}

// Raw stack scan: recover plausible return addresses even when unwinding
// cannot cross a signal frame / a library without CFI. Capped and limited
// to readable stack bytes.
void scanStack(uintptr_t sp, int *index) {
    if (g_crashStackLo == 0 || g_crashStackHi == 0 || sp < g_crashStackLo ||
        sp >= g_crashStackHi)
        return;
    uintptr_t addr =
        (sp + sizeof(uintptr_t) - 1) & ~(sizeof(uintptr_t) - 1);
    uintptr_t end = g_crashStackHi;
    if (end - addr > 64 * 1024)
        end = addr + 64 * 1024;
    int hits = 0;
    uintptr_t seen[48];
    int seenCount = 0;
    for (; addr + sizeof(uintptr_t) <= end && hits < 48;
         addr += sizeof(uintptr_t)) {
        const uintptr_t value =
            *reinterpret_cast<const uintptr_t *>(addr);
        if (execRangeIndex(value) < 0)
            continue;
        bool duplicate = false;
        for (int i = 0; i < seenCount; ++i)
            if (seen[i] == value)
                duplicate = true;
        if (duplicate)
            continue;
        seen[seenCount++] = value;
        crashPrintf("stack[+0x%llx] ", static_cast<unsigned long long>(addr - sp));
        writeAddress(index, value, "stack");
        ++hits;
    }
}

// Best-effort fatal-signal report: signal/fault details, registers, a real
// stack walk from the ucontext, a frame-pointer/stack-scan fallback and the
// process maps. Async-signal-safe APIs where practical; dladdr/backtrace are
// best-effort. Re-raises so coredumpctl still gets its core.
void crashHandler(int sig, siginfo_t *info, void *context) {
    const char *name = signalName(sig);
    crashPrintf("\n=== box crash: signal %d (%s) ===\n", sig, name);
#ifdef BOX_VERSION
    crashPrintf("version: %s\n", BOX_VERSION);
#endif
#if defined(__linux__)
    const long tid = static_cast<long>(::syscall(SYS_gettid));
#else
    const long tid = static_cast<long>(::getpid());
#endif
    char thread[64] = {0};
    if (const int tf = ::open("/proc/self/comm", O_RDONLY); tf >= 0) {
        const ssize_t n = ::read(tf, thread, sizeof(thread) - 1);
        ::close(tf);
        if (n > 0) {
            thread[n] = '\0';
            char *nl = std::strchr(thread, '\n');
            if (nl)
                *nl = '\0';
        }
    }
    char exe[512] = {0};
    const ssize_t exeLen =
        ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (exeLen > 0)
        exe[exeLen] = '\0';
    crashPrintf("pid: %ld  tid: %ld  thread: %s\n", static_cast<long>(::getpid()),
                tid, thread[0] ? thread : "?");
    crashPrintf("exe: %s\n", exe[0] ? exe : "?");
    if (info) {
        if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE)
            crashPrintf("fault address: %p  si_code: %d\n", info->si_addr,
                        info->si_code);
        else
            crashPrintf("si_code: %d\n", info->si_code);
    }

    uintptr_t pc = 0;
    uintptr_t sp = 0;
    uintptr_t bp = 0;
#if defined(__x86_64__)
    if (context) {
        auto *uc = static_cast<ucontext_t *>(context);
        pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
        sp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
        bp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RBP]);
    }
#elif defined(__aarch64__)
    if (context) {
        auto *uc = static_cast<ucontext_t *>(context);
        pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
        sp = static_cast<uintptr_t>(uc->uc_mcontext.sp);
        bp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]);
    }
#endif

    loadRanges(sp);
    crashText("--- registers ---\n");
    writeRegisters(context);

    crashText("--- backtrace ---\n");
    int index = 0;
    if (pc)
        writeAddress(&index, pc, "fault");
    const int beforeUnwind = index;
    unwindFromContext(context, &index);
#ifdef BOX_HAVE_LIBUNWIND
    if (index == beforeUnwind)
        backtraceFallback(&index);
#else
    backtraceFallback(&index);
#endif
    walkFramePointers(bp, sp, &index);

    crashText("--- stack scan ---\n");
    scanStack(sp, &index);

    writeMaps();
    crashText("--- end of crash report ---\n");
    crashText("hint: scripts/symbolize-crash.py <this log> resolves the frames\n");
    if (g_crashFd >= 0)
        (void)!::fsync(g_crashFd);
    // SA_RESETHAND already restored the default action; re-raise so the
    // kernel writes a core and coredumpctl/systemd-coredump can pick it up.
    ::raise(sig);
    std::_Exit(128 + sig);
}

void installCrashHandler(const QString &logPath) {
    const QString path =
        QFileInfo(logPath).absolutePath() + QStringLiteral("/box-crash.log");
    g_crashFd = ::open(QFile::encodeName(path).constData(),
                       O_WRONLY | O_CREAT | O_APPEND, 0644);
    const QString mapsPath =
        QFileInfo(logPath).absolutePath() +
        QStringLiteral("/box-crash-maps.log");
    const QByteArray mapsBytes = QFile::encodeName(mapsPath);
    g_mapsFd = ::open(mapsBytes.constData(), O_WRONLY | O_CREAT | O_APPEND,
                      0644);
    g_mapsPath[0] = '\0';
    if (g_mapsFd >= 0) {
        std::strncpy(g_mapsPath, mapsBytes.constData(),
                     sizeof(g_mapsPath) - 1);
        g_mapsPath[sizeof(g_mapsPath) - 1] = '\0';
    }
    // Warm up lazy loader/unwinder/snprintf state before a signal.
    Dl_info info;
    (void)::dladdr(reinterpret_cast<void *>(&installCrashHandler), &info);
    char warm[8];
    (void)std::snprintf(warm, sizeof(warm), "w");
    (void)warm;
#ifdef BOX_HAVE_BACKTRACE
    void *warmFrames[1];
    (void)backtrace(warmFrames, 1);
#endif
#ifdef BOX_HAVE_LIBUNWIND
    unw_context_t warmContext;
    if (unw_getcontext(&warmContext) == 0) {
        unw_cursor_t warmCursor;
        (void)unw_init_local(&warmCursor, &warmContext);
    }
#endif
    stack_t ss{};
    ss.ss_sp = g_altStack;
    ss.ss_size = sizeof(g_altStack);
    ss.ss_flags = 0;
    (void)sigaltstack(&ss, nullptr);
    for (const int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        struct sigaction sa {};
        sa.sa_sigaction = crashHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
        sigaction(sig, &sa, nullptr);
    }
}
#else
void installCrashHandler(const QString &) {}
#endif

// Harmless-but-chatty subsystems: their Debug/Info output is volume, not
// signal (hardware-decode probes, audio backends, Chromium internals).
// Matched case-insensitively; warnings and errors from these still land.
bool isSpam(const QString &msg) {
    static const char *kNoise[] = {
        "vdpau",       "vaapi",        "libva",      "webgpu",
        "dawn",        "swiftshader",  "pulseaudio", "pulse audio",
        "alsa",        "ffmpeg",       "libav",      "swscale",
        "swresample",  "avc",          "h264",       "hevc",
        "chromium",    "gpu process",  "angle",      "vulkan",
        "qt.webengine", "dbus",        "xkb",        "fcitx",
        "ibus",        "libinput",
    };
    for (const char *n : kNoise) {
        if (msg.contains(QString::fromLatin1(n), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

void rotateLocked() {
    g_file.close();
    // box.log -> box.log.1 -> box.log.2 (oldest dropped).
    QFile::remove(g_path + QStringLiteral(".%1").arg(g_backups));
    for (int i = g_backups - 1; i >= 1; --i) {
        QFile::rename(g_path + QStringLiteral(".%1").arg(i),
                      g_path + QStringLiteral(".%1").arg(i + 1));
    }
    QFile::rename(g_path, g_path + QStringLiteral(".1"));
    g_file.setFileName(g_path);
    if (!g_file.open(QIODevice::WriteOnly | QIODevice::Append |
                     QIODevice::Text))
        return; // read-only dir etc: stderr logging continues
    g_size = g_file.size();
}

void handler(QtMsgType type, const QMessageLogContext &ctx,
             const QString &msg) {
    if (msg.trimmed().isEmpty())
        return;
    const char *level = nullptr;
    bool noisy = false;
    switch (type) {
    case QtDebugMsg:
        level = "DEBUG";
        noisy = true;
        break;
    case QtInfoMsg:
        level = "INFO";
        noisy = true;
        break;
    case QtWarningMsg:
        level = "WARN";
        break;
    case QtCriticalMsg:
        level = "ERROR";
        break;
    case QtFatalMsg:
        level = "FATAL";
        break;
    }
    if (noisy && isSpam(msg))
        return; // volume, not signal
    QString line = QStringLiteral("[%1 %2%3] %4\n")
                       .arg(QDateTime::currentDateTime().toString(
                           QStringLiteral("hh:mm:ss")))
                       .arg(QString::fromLatin1(level))
                       .arg(ctx.category ? QStringLiteral(" ") +
                                               QString::fromLatin1(ctx.category)
                                         : QString())
                       .arg(msg.trimmed());
    const QByteArray bytes = line.toUtf8();
    fputs(bytes.constData(), stderr);
    QMutexLocker lock(&g_lock);
    if (g_file.isOpen()) {
        if (g_maxBytes > 0 && g_size + bytes.size() > g_maxBytes)
            rotateLocked();
        if (g_file.isOpen()) {
            g_file.write(bytes);
            g_file.flush();
            g_size += bytes.size();
        }
    }
    if (type == QtFatalMsg)
        abort();
}
} // namespace

namespace AppLog {
void install(const QString &filePath, qint64 maxBytes, int backups) {
    QMutexLocker lock(&g_lock);
    g_path = filePath;
    g_maxBytes = maxBytes;
    g_backups = qMax(1, backups);
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    g_file.setFileName(filePath);
    if (!g_file.open(QIODevice::WriteOnly | QIODevice::Append |
                     QIODevice::Text))
        g_file.setFileName(QString()); // stderr only from here
    g_size = g_file.size();
    lock.unlock();
    installCrashHandler(filePath);
    qInstallMessageHandler(handler);
}
} // namespace AppLog
