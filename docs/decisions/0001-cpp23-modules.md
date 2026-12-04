# ADR-0001: C++23 и модули

- **Статус:** принято (верификация spike — следующим шагом реализации)
- **Дата:** 2026-12-04

## Контекст

Требование: сервер на C++23 с модулями. Реальность поддержки (проверено по первоисточникам):

- CMake строит модули с 3.28 ([cmake-cxxmodules](https://cmake.org/cmake/help/latest/manual/cmake-cxxmodules.7.html));
- GCC 15+ даёт `import std;` экспериментально ([релиз-ноты GCC 15.1](https://gcc.gnu.org/pipermail/gcc-announce/2025/000185.html));
  на практике работает 15.1+/16.1;
- Clang — с libc++, полная поддержка с 17+/19+ ([cppreference](https://en.cppreference.com/w/cpp/compiler_support/23));
- apple-clang — partial без предсобранного `import std;` ([cppreference: Modules](https://en.cppreference.com/w/cpp/compiler_support/20)) —
  касается только клиентского ядра (ADR-0010).

## Решение

1. **Сервер**: собственный код — именованные модули `mb.*`; сторонние библиотеки — классические
   заголовки, обёрнутые в приватные partition-модули; `import std;` — через `try_compile`-пробу
   с автоматическим fallback на `<...>`.
2. **Тулчейн**: Nix-flake пинит GCC ≥15 или Clang ≥19 + libc++, CMake ≥3.28 (используем 4.x),
   Ninja, ccache; CI гоняет обе связки.
3. **Клиентское ядро**: API — заголовки, модули — внутри, где поддерживаются — отдельно, ADR-0010.

## Последствия

- Стандарт: C++23 (`std::expected`, `std::print`, ranges, deducing this); C++26 — по мере появления
  в обоих тулчейнах.
- Пока не верифицировано сборкой в этом окружении (spike — следующий шаг реализации): на машине
  есть GCC 16.2 (`import std;` требует сборки модуля std из исходников libstdc++ либо fallback),
  clang отсутствует, но доступен через nix. Если spike покажет блокеры — этот ADR получит
  зафиксированный fallback (заголовки) без смены архитектурного решения.
