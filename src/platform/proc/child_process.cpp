/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "child_process.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace platform::proc {
namespace {

void set_nonblock(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void set_cloexec(int fd) {
    const int flags = fcntl(fd, F_GETFD, 0);
    fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

} // namespace

ChildProcess::~ChildProcess() {
    stop(500);
}

bool ChildProcess::start(const std::vector<std::string>& argv, bool pipe_stdin, bool pipe_stdout,
                         bool pipe_stderr, bool merge_stderr, std::string& error) {
    stop(0);
    if (argv.empty()) {
        error = "empty command";
        return false;
    }
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    const auto fail = [&](const char* what) {
        error = std::string(what) + ": " + std::strerror(errno);
        for (int fd : {in_pipe[0], in_pipe[1], out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) {
            if (fd >= 0) close(fd);
        }
        return false;
    };
    if (pipe_stdin && pipe(in_pipe) != 0) return fail("pipe");
    if (pipe_stdout && pipe(out_pipe) != 0) return fail("pipe");
    if (pipe_stderr && !merge_stderr && pipe(err_pipe) != 0) return fail("pipe");

    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        return fail("fork");
    }
    if (pid == 0) {
        setpgid(0, 0);
        // Default signal dispositions in the child (the app installs SIGINT/SIGTERM/SIGPIPE handlers).
        std::signal(SIGINT, SIG_DFL);
        std::signal(SIGTERM, SIG_DFL);
        std::signal(SIGPIPE, SIG_DFL);
        const int devnull = open("/dev/null", O_RDWR);
        dup2(pipe_stdin ? in_pipe[0] : devnull, STDIN_FILENO);
        dup2(pipe_stdout ? out_pipe[1] : devnull, STDOUT_FILENO);
        if (merge_stderr && pipe_stdout) {
            dup2(out_pipe[1], STDERR_FILENO);
        } else {
            dup2(pipe_stderr ? err_pipe[1] : devnull, STDERR_FILENO);
        }
        // Close everything else.
        const long max_fd = sysconf(_SC_OPEN_MAX);
        for (int fd = 3; fd < (max_fd > 0 && max_fd < 4096 ? max_fd : 4096); ++fd) close(fd);
        execvp(args[0], args.data());
        _exit(127);
    }
    setpgid(pid, pid);  // race-free with the child's own call
    pid_ = pid;
    exit_status_ = 0;
    if (pipe_stdin) {
        close(in_pipe[0]);
        stdin_fd_ = in_pipe[1];
        set_cloexec(stdin_fd_);
    }
    if (pipe_stdout) {
        close(out_pipe[1]);
        stdout_fd_ = out_pipe[0];
        set_nonblock(stdout_fd_);
        set_cloexec(stdout_fd_);
    }
    if (pipe_stderr && !merge_stderr) {
        close(err_pipe[1]);
        stderr_fd_ = err_pipe[0];
        set_nonblock(stderr_fd_);
        set_cloexec(stderr_fd_);
    }
    return true;
}

void ChildProcess::close_stdin() {
    if (stdin_fd_ >= 0) {
        close(stdin_fd_);
        stdin_fd_ = -1;
    }
}

void ChildProcess::close_fds() {
    close_stdin();
    if (stdout_fd_ >= 0) close(stdout_fd_);
    if (stderr_fd_ >= 0) close(stderr_fd_);
    stdout_fd_ = stderr_fd_ = -1;
}

bool ChildProcess::running() {
    if (pid_ <= 0) {
        return false;
    }
    int status = 0;
    const pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == 0) {
        return true;
    }
    if (r == pid_) {
        exit_status_ = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
    pid_ = -1;
    return false;
}

void ChildProcess::stop(int grace_ms) {
    close_stdin();
    if (pid_ > 0) {
        kill(-pid_, SIGTERM);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(grace_ms);
        while (running() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (pid_ > 0) {
            kill(-pid_, SIGKILL);
            int status = 0;
            waitpid(pid_, &status, 0);
            exit_status_ = 137;
            pid_ = -1;
        }
    }
    close_fds();
}

bool read_lines(int fd, std::string& partial, std::vector<std::string>& lines) {
    if (fd < 0) {
        return false;
    }
    char buf[1024];
    while (true) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; ++i) {
                const char c = buf[i];
                if (c == '\n' || c == '\r') {
                    if (!partial.empty()) {
                        lines.push_back(partial);
                        partial.clear();
                    }
                } else if (partial.size() < 4096) {
                    partial.push_back(c);
                }
            }
            continue;
        }
        if (n == 0) {
            return false;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }
}

bool find_executable(const std::string& name, std::string* resolved) {
    const auto is_exec = [](const std::string& path) {
        struct stat st {};
        return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(path.c_str(), X_OK) == 0;
    };
    if (name.find('/') != std::string::npos) {
        if (is_exec(name)) {
            if (resolved) *resolved = name;
            return true;
        }
        return false;
    }
    const char* path = std::getenv("PATH");
    std::string paths = path ? path : "/usr/local/bin:/usr/bin:/bin";
    paths += ":/usr/local/bin:/usr/bin:/bin:/usr/sbin";
    std::size_t start = 0;
    while (start <= paths.size()) {
        const auto colon = paths.find(':', start);
        const std::string dir = paths.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
        if (!dir.empty() && is_exec(dir + "/" + name)) {
            if (resolved) *resolved = dir + "/" + name;
            return true;
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return false;
}

} // namespace platform::proc
