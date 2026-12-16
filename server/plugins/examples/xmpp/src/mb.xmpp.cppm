/* mb.xmpp.cppm — bridge.xmpp: интерфейс модуля примера (docs/specs/modules.md MOD-2-3/MOD-3).
 *
 * Логика транспорта — в implementation partition `mb.xmpp_impl.cpp`
 * (`module mb.xmpp:impl;`); здесь объявление класса аддона и точка входа
 * (`MB_PLUGIN(XmppBridge);` внизу — одна строка, без extern-деклараций и
 * ABI-типов). Макрос живёт в sdk/mb_kit_entry.h; его include — только в GMF
 * (header unit CMake 4.5 не поддерживает — fallback по §MOD-3, ADR-0013).
 * GMF-заголовки ниже — C/POSIX-набор модуля (GMF не наследуется между юнитами
 * модуля, поэтому impl-партиция повторяет свой набор в собственном GMF; это
 * C-заголовки, а не бизнес-код — правила MOD-2 не нарушаются).
 *
 * Два режима работы (см. mb.xmpp_impl.cpp):
 *   - без кредов (jid/password пусты) — stanza уходит в лог ядра: test/mode для E2E;
 *   - с кредами — минимальный реальный XMPP-транспорт:
 *       TCP(host:5222) → <stream:stream> → SASL PLAIN → новый stream →
 *       resource bind → <presence/> → <presence><tune>… (XEP-0118) → </stream:stream>.
 */
module;

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <initializer_list>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include <mb_kit_entry.h>

export module mb.xmpp;

import mb.kit;

export class XmppBridge : public Mb::Addon {
public:
    std::string id() const override;
    std::string manifest() const override;

    // Креды аддона из конфига в БД; пустые jid/password → лог-режим (test/mode).
    void configure(const std::string& config_json) override;

    // PLUG-2/PLUG-8: событие шины listen.play/listen.complete (data: {"track":{...}}).
    void onEvent(const std::string& type, const std::string& data_json) override;

private:
    std::string jid_;
    std::string password_;
    std::string host_;
    int port_ = 5222;
};

MB_PLUGIN(XmppBridge);
