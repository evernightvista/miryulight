// Privileged helper used by MiryuLight to end or stop processes that belong to
// another user. pkexec runs it after polkit authentication; it only accepts the
// signals the application offers and verifies the process start time so a
// recycled PID is never signalled by mistake.

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <unistd.h>

namespace {

bool readStartTime(pid_t pid, long long *start)
{
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%d/stat", static_cast<int>(pid));
    std::FILE *file = std::fopen(path, "r");
    if (file == nullptr) {
        return false;
    }
    char line[4096];
    const std::size_t size = std::fread(line, 1, sizeof(line) - 1, file);
    std::fclose(file);
    if (size == 0) {
        return false;
    }
    line[size] = '\0';

    // The command name is wrapped in parentheses and may contain spaces, so
    // parse from after the closing parenthesis. The start time is field 22.
    char *close = std::strrchr(line, ')');
    if (close == nullptr) {
        return false;
    }
    char *cursor = close + 2;
    for (int field = 3; field <= 22; ++field) {
        while (*cursor == ' ') {
            ++cursor;
        }
        if (*cursor == '\0') {
            return false;
        }
        if (field == 22) {
            *start = std::strtoll(cursor, nullptr, 10);
            return true;
        }
        while (*cursor != '\0' && *cursor != ' ') {
            ++cursor;
        }
    }
    return false;
}

bool allowedSignal(int signal)
{
    return signal == SIGTERM || signal == SIGKILL || signal == SIGSTOP || signal == SIGCONT;
}

} // namespace

int main(int argc, char **argv)
{
    int signal = SIGTERM;
    int pid = -1;
    long long start = -1;

    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--signal") == 0 && index + 1 < argc) {
            signal = std::atoi(argv[++index]);
        } else if (std::strcmp(argv[index], "--pid") == 0 && index + 1 < argc) {
            pid = std::atoi(argv[++index]);
        } else if (std::strcmp(argv[index], "--start") == 0 && index + 1 < argc) {
            start = std::strtoll(argv[++index], nullptr, 10);
        }
    }

    if (pid <= 1 || start <= 0 || !allowedSignal(signal)) {
        std::fprintf(stderr, "invalid arguments\n");
        return 1;
    }
    if (geteuid() != 0) {
        std::fprintf(stderr, "this helper must run as root\n");
        return 4;
    }

    long long actual = 0;
    if (!readStartTime(static_cast<pid_t>(pid), &actual) || actual != start) {
        std::fprintf(stderr, "the process has already exited\n");
        return 2;
    }
    if (::kill(static_cast<pid_t>(pid), signal) != 0) {
        std::fprintf(stderr, "%s\n", std::strerror(errno));
        return 3;
    }
    return 0;
}
