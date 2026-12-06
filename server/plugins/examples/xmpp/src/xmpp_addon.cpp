/* xmpp_addon.cpp — точка входа аддона bridge.xmpp (C-ABI для dlopen).
 *
 * Вся логика — в модуле примера: `mb.xmpp.cppm` (интерфейс) +
 * `mb.xmpp_impl.cpp` (`module mb.xmpp:impl;`). Здесь только мост класс → ABI
 * из mb.kit; в авторском коде ни одной include-директивы (docs/specs/modules.md MOD-2-3).
 */
import mb.kit;
import mb.xmpp;

extern "C" __attribute__((visibility("default")))
const MbPluginV1* mbPluginEntry() {
    return Mb::Bridge<XmppBridge>::vtable();
}
