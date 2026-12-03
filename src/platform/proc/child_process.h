/*
 * SPDX-FileCopyrightText: 2026 MarcS7 - IS0LTD
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Minimal child process with pipes (fork + execvp), own process group so the
 * whole tree can be stopped. Used to run rtl_fm and direwolf.
 */

#pragma once

#include <string>
#include <sys/types.h>
#include <vector>

namespace platform::proc {

class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess();
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    // argv[0] is looked up in PATH. Pipes requested with the flags are
    // available as stdin_fd()/stdout_fd()/stderr_fd() (non-blocking for reads).
    // stderr can be merged into stdout.
    bool start(const std::vector<std::string>& argv, bool pipe_stdin, bool pipe_stdout,
               bool pipe_stderr, bool merge_stderr, std::string& error);
    // SIGTERM to the process group, SIGKILL after `grace_ms`, then reap.
    void stop(int grace_ms = 1500);
    // True while the child has not exited (reaps it when it has).
    bool running();
    int exit_status() const { return exit_status_; }  // valid once not running
    pid_t pid() const { return pid_; }

    int stdin_fd() const { return stdin_fd_; }
    int stdout_fd() const { return stdout_fd_; }
    int stderr_fd() const { return stderr_fd_; }
    void close_stdin();

private:
    void close_fds();
    pid_t pid_{-1};
    int stdin_fd_{-1};
    int stdout_fd_{-1};
    int stderr_fd_{-1};
    int exit_status_{0};
};

// Reads available bytes from a non-blocking fd and splits complete lines.
// Returns false on EOF/error.
bool read_lines(int fd, std::string& partial, std::vector<std::string>& lines);

// True when `name` resolves to an executable (absolute path or in PATH).
bool find_executable(const std::string& name, std::string* resolved = nullptr);

} // namespace platform::proc
