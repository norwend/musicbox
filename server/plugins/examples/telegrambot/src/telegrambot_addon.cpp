/* telegrambot_addon.cpp — точка входа аддона bot.telegram (C-ABI для dlopen).
 *
 * Вся логика — в модуле примера `mb.telegrambot.cppm` (GMF с <signal.h> + класс);
 * здесь только мост класс → ABI из mb.kit; в авторском коде ни одной include-директивы
 * (docs/specs/modules.md MOD-2-4).
 */
import mb.kit;
import mb.telegrambot;

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<TelegramBotAddon>::vtable();
}
