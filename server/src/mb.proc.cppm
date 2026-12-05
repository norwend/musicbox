/* mb.proc.cppm — запуск внешних процессов без shell (fork+execvp).
 *
 * Мотивация: пути файлов, теги и текст cue — недоверенные строки, поэтому их
 * нельзя подставлять в команду shell (см. H1). Здесь argv передаётся процессу
 * как массив, без интерпретации метасимволов.
 */
export module mb.proc;

export import std;

export namespace Mb {

// Запускает процесс argv (argv[0] — программа, ищется в PATH) и ждёт его
// завершения. stdout направляется в /dev/null, stderr наследуется. Возвращает
// exit-код (WEXITSTATUS) при штатном завершении, -1 при ошибке spawn/signal.
int runProcess(const std::vector<std::string>& argv);

// Потоковый запуск: stdout процесса — pipe, читаемый родителем. stderr наследуется.
// При успехе pid > 0 и stdout_fd >= 0 (закрывает вызывающий). Ошибка → pid == -1.
struct SpawnedPipe {
    int pid = -1;
    int stdout_fd = -1;
};
SpawnedPipe spawnProcessPipe(const std::vector<std::string>& argv);

// Ждёт завершения процесса и возвращает exit-код (или -1).
int waitProcess(int pid);

}  // namespace Mb
