// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cerrno>
#include <string>
#include <sys/wait.h>
#include <sys/socket.h>
#include <stdexcept>
#include <unistd.h>
#include <vector>

inline int wait_zenity(pid_t pid) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

inline int run_zenity(const std::vector<std::string> &args, std::string *captured = nullptr) {
    int pipe_fd[2] = {-1, -1};
    if (captured && pipe(pipe_fd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        if (captured) { close(pipe_fd[0]); close(pipe_fd[1]); }
        return -1;
    }
    if (pid == 0) {
        if (captured) {
            dup2(pipe_fd[1], STDOUT_FILENO);
            close(pipe_fd[0]);
            close(pipe_fd[1]);
        }
        std::vector<char *> argv;
        argv.reserve(args.size() + 2);
        std::string prog = "zenity";
        argv.push_back(prog.data());
        for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execvp("zenity", argv.data());
        _exit(127);
    }
    if (captured) {
        close(pipe_fd[1]);
        char buf[1024];
        ssize_t n = 0;
        while ((n = read(pipe_fd[0], buf, sizeof buf)) > 0) captured->append(buf, static_cast<size_t>(n));
        close(pipe_fd[0]);
        while (!captured->empty() && (captured->back() == '\n' || captured->back() == '\r')) captured->pop_back();
    }
    return wait_zenity(pid);
}

// A closed progress window must not interrupt a partially written installation.
class ZenityProgress {
    int stream;
    pid_t pid;
public:
    explicit ZenityProgress(const std::string &title) {
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets))
            throw std::runtime_error("Progress stream unavailable. Restart setup.");
        pid = fork();
        if (!pid) {
            close(sockets[0]);
            dup2(sockets[1], STDIN_FILENO);
            close(sockets[1]);
            execlp("zenity", "zenity", "--progress", title.c_str(), "--auto-close", "--no-cancel",
                   "--width=480", "--text=Preparing disc image", static_cast<char *>(nullptr));
            _exit(127);
        }
        close(sockets[1]);
        stream = sockets[0];
        if (pid < 0) {
            close(stream);
            throw std::runtime_error("Cannot open progress window. Restart setup.");
        }
    }
    void update(int percent, const std::string &text) {
        auto message = "# " + text + "\n" + std::to_string(percent) + "\n";
        send(stream, message.data(), message.size(), MSG_NOSIGNAL);
    }
    ~ZenityProgress() {
        close(stream);
        wait_zenity(pid);
    }
};
