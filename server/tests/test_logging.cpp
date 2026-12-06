// mb-logging-tests: LOG-1 — файловый лог с ротацией на два поколения
// (server.log → server.log.1), префикс времени в файле, [info]/[warn].
import std;
import mb.core;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) {
            std::cerr << "FAIL: " << what << '\n';
            ++failures;
        }
    };

    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    dir /= "mb-logging-tests-" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    const auto log_path = dir / "server.log";
    const auto rotated_path = dir / "server.log.1";
    Mb::setLogFile(log_path, 1024);

    const auto read_file = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream content;
        content << in.rdbuf();
        return content.str();
    };

    Mb::logInfo("first line");
    Mb::logInfo("second line");

    check(std::filesystem::exists(log_path), "server.log created");
    auto content = read_file(log_path);
    check(content.find("[info] first line") != std::string::npos, "logInfo writes [info] to file");
    check(content.find("[info] second line") != std::string::npos,
          "second logInfo line is appended to file");
    // Формат времени LOG: yyyy-MM-ddTHH:mm:ss.SSS±HH:MM в начале строки.
    const std::regex stamp(R"(^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}[+-]\d{2}:\d{2} \[info\] )");
    check(std::regex_search(content, stamp), "file line starts with LOG timestamp");

    // Переполнение лимита: 200-байтовые строки — после 4-й срабатывает ротация.
    const std::string long_line(200, 'x');
    for (int i = 0; i < 6; ++i) Mb::logInfo(long_line);

    check(std::filesystem::exists(rotated_path), "rotation produced server.log.1");
    check(std::filesystem::file_size(log_path) <= 1024, "new server.log is below the limit");
    const auto old_content = read_file(rotated_path);
    check(old_content.find("[info] first line") != std::string::npos,
          "pre-rotation lines moved to server.log.1");
    check(old_content.find("[info] " + long_line) != std::string::npos,
          "rotated file contains overflow line");
    const auto new_content = read_file(log_path);
    check(new_content.find("[info] " + long_line) != std::string::npos,
          "new server.log continues after rotation");

    // logWarn пишет [warn] и в stderr, и в файл.
    Mb::logWarn("warn line");
    content = read_file(log_path);
    check(content.find("[warn] warn line") != std::string::npos, "logWarn writes [warn] to file");

    // Повторная инициализация на новый файл (как при старте процесса).
    Mb::setLogFile(dir / "second.log", 1024);
    check(std::filesystem::exists(dir / "second.log"), "setLogFile creates a fresh log file");
    Mb::setLogFile(log_path, 1024);
    Mb::logInfo("after reopen");
    content = read_file(log_path);
    check(content.find("[info] after reopen") != std::string::npos,
          "logging works after reopening the file");

    std::filesystem::remove_all(dir, ec);

    if (failures == 0) {
        std::cout << "mb-logging-tests: OK\n";
        return 0;
    }
    std::cerr << "mb-logging-tests: " << failures << " failure(s)\n";
    return 1;
}
