/* mb.proc_impl.cpp — fork+execvp без shell. */
module;

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

module mb.proc:impl;
import mb.proc;

import std;

namespace {

// Запускает argv через fork+execvp. stdout: при use_pipe=true — pipe (читаемый
// конец вернётся в *out_read_fd), иначе — /dev/null. stderr наследуется.
// Возвращает 0 при успешном spawn (pid в *out_pid), -1 при ошибке.
int spawn(const std::vector<std::string>& argv, bool use_pipe, int* out_pid, int* out_read_fd) {
    if (argv.empty()) return -1;

    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& arg : argv) args.push_back(const_cast<char*>(arg.c_str()));
    args.push_back(nullptr);

    int pipefd[2] = {-1, -1};
    if (use_pipe && ::pipe(pipefd) != 0) return -1;

    const pid_t pid = ::fork();
    if (pid < 0) {
        if (pipefd[0] >= 0) ::close(pipefd[0]);
        if (pipefd[1] >= 0) ::close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        // Дочерний процесс.
        if (use_pipe) {
            ::dup2(pipefd[1], STDOUT_FILENO);
            ::close(pipefd[0]);
            ::close(pipefd[1]);
        } else {
            const int devnull = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
            if (devnull >= 0) {
                ::dup2(devnull, STDOUT_FILENO);
                ::close(devnull);
            }
        }
        ::execvp(args[0], args.data());
        ::_exit(127);  // exec не удался — стандартный код «команда не найдена»
    }

    // Родитель.
    if (use_pipe) {
        ::close(pipefd[1]);
        *out_read_fd = pipefd[0];
    }
    *out_pid = pid;
    return 0;
}

}  // namespace

int Mb::runProcess(const std::vector<std::string>& argv) {
    int pid = -1;
    if (spawn(argv, /*use_pipe=*/false, &pid, nullptr) != 0) return -1;
    return waitProcess(pid);
}

Mb::SpawnedPipe Mb::spawnProcessPipe(const std::vector<std::string>& argv) {
    SpawnedPipe result;
    if (spawn(argv, /*use_pipe=*/true, &result.pid, &result.stdout_fd) != 0) {
        result.pid = -1;
        result.stdout_fd = -1;
    }
    return result;
}

int Mb::waitProcess(int pid) {
    if (pid <= 0) return -1;
    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
