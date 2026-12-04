/* mb.watch.cppm — inotify-watch библиотеки: новые/изменённые файлы → автоскан. */
export module mb.watch;

export import std;
import mb.db;

export namespace Mb {

// Наблюдает roots (рекурсивно, inotify): новые/изменённые файлы → дебаунс 1 с → scan().
void startWatchWorker(Db& db, const std::vector<std::filesystem::path>& roots,
                      const std::filesystem::path& split_dir);

}  // namespace Mb
