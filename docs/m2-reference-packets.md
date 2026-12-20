# М2 — Эталонные пакеты протокола 37 (Mac-клиент ↔ Windows-хост b73)

Этап М2 ТЗ: Mac-клиент должен понимать пакеты Windows-хоста Anomaly Coop b73 (протокол 37).
Документ фиксирует: (1) полный список сообщений, (2) побайтовые эталоны ключевых сообщений,
(3) инварианты endian/alignment между MSVC и clang, (4) мини-инструмент `packet_dump`,
(5) результат побайтовой сверки порта apple ↔ эталона engine-b73.

Источники (только чтение):
- `engine-b73/src/xrCoop/` — ядро b73: `coop_wire.h/.cpp`, `coop_protocol.h/.cpp`, `coop_session.cpp`.
  PlayerState: `engine-b73/src/xrGame/coop/coop_players.{h,cpp}`.
- `coop-b73/` — репозиторий мода (gamedata/scripts/tests). Собственной копии wire-кодирования
  **не содержит**: его C++-тесты (`tests/test_*.cpp`) компилируются против тех же заголовков xrCoop
  (`#include "coop_session.h"`, `coop_syncstore.h`), т.е. против того же кода сериализации.
  Отличий в wire-кодировании между engine-b73 и coop-b73 нет — код один.
- `apple/src/xrCoop/` — порт (М1, с фиксом NET-01 в `coop_manifest.h`).

Формат пакета: первые 2 байта — номер `Msg` little-endian (читаются в `Session::dispatch`,
`coop_session.cpp:863–868`: `type = bytes[0] | bytes[1]<<8`), дальше тело сообщения.
Все поля little-endian, строки = LEB128-длина (varu) + сырые байты без нуля.

---

## 1. Полный список сообщений протокола 37

Источник: `enum class Msg : uint16_t`, `coop_protocol.h:46–235`. «Значения — часть протокола: только добавлять»
(L45). Направления — по комментариям заголовка и таблице `msg_sender` (`coop_protocol.cpp:211–356`).

### Ядро (обрабатывается в Session, 0x0001–0x000D)

| Значение | Имя | Направление | Назначение |
|---|---|---|---|
| 0x0001 | Hello | клиент → хост | Первый пакет после коннекта: версия протокола, build, контент, ключ, ник, роль, правила |
| 0x0002 | Welcome | хост → клиент | Принят: слот клиента, токен сессии, ник хоста, max_players, world epoch, флаги, режим |
| 0x0003 | Reject | хост → клиент | Отказ (ProtocolMismatch, BuildMismatch, ContentMismatch+манифест, …), затем disconnect |
| 0x0004 | Bye | обе стороны | Корректный уход, тело — строка-причина |
| 0x0005 | BlobBegin | обе | Заголовок bulk-передачи: u32 id, u32 kind, u64 size, u32 crc, u32 world epoch (`coop_session.cpp:2000–2004`, сборка: `:2138–2142`) |
| 0x0006 | BlobChunk | обе | u32 id + кусок данных (bulk) |
| 0x0007 | BlobEnd | обе | Конец blob (в т.ч. ранняя отмена) |
| 0x0008 | PeerList | хост → всем | varu n, n × {u32 slot, str nick, u32 key_hash, u8 flags}, затем varu d, d × {u32 slot, str reason} ушедших (`coop_protocol.h:409`) |
| 0x0009 | Chat | клиент → хост: str; хост → всем: u32 from + str | Релей чата (`coop_session.cpp:1942–1989`) |
| 0x000A | WorldEpoch | клиент → хост | u32 world epoch, к которому клиент возвращается |
| 0x000B | OperatorCommand | оператор → сервер | Одна консольная строка (str) |
| 0x000C | ContentRules | хост → клиент | Итоговые правила сравнения контента (varu \|local\|, строки, varu \|check\|, строки; `coop_content_rules.cpp:220–230`) |
| 0x000D | ContentFp | клиент → хост | Те правила + u64 fingerprint под ними |

### Жизненный цикл сессии/join/мира (0x0100–0x010A)

| Значение | Имя | Направление | Назначение |
|---|---|---|---|
| 0x0100 | JoinRequest (GameBase) | клиент → хост | Готов принимать мир; **пустое тело** (`coop_join.cpp:593`: `send(..., Writer())`) |
| 0x0101 | WorldBlob | хост → клиент | Идёт blob id сохранения мира (см. BlobBegin/BlobChunk/BlobEnd, kind BlobWorldSave; `coop_join.cpp:372–373`, `coop_session.cpp:2880–2914`) |
| 0x0102 | WorldLoaded | клиент → хост | Сейв загружен, локальный актор готов |
| 0x0103 | JoinComplete | хост → клиент | Догоняющая синхронизация окончена; **пустое тело** (`coop_join.cpp:517`) |
| 0x0104 | SessionReset | хост → всем | Мир заменён (хост загрузил): str причина, u32 новый epoch; рек.join |
| 0x0105 | LevelChange | хост → всем | Групповой переход, рек.join после |
| 0x0106 | TransitionVote | клиент → хост | u8 op (ready/cancel/consent/route), u16 level changer, [u16 route] |
| 0x0107 | AvatarList | хост → всем | u8 count, count × (u16 avatar, u32 peer) — кто играет каждого персонажа |
| 0x0108 | CharOffer | хост → клиент | u8 eco, u32 points, u8 flags, str level, str refusal, str faction |
| 0x0109 | CharChoice | клиент → хост | str faction, u8 count, count × str section |
| 0x010A | TransitionState | хост → всем | Кто ждёт у какого выхода (coop_transition.h StateMsg) |

### Игроки (0x0110–0x011A)

| Значение | Имя | Направление | Назначение |
|---|---|---|---|
| 0x0110 | PlayerState | owner → хост → всем (Unreliable) | Снимок движения/анимации: u16 avatar + players::State (см. §2.6) |
| 0x0111 | PlayerVitals | клиент → хост | Здоровье, кровотечение, радиация, сытость; опц. хвост-раскладка вещей |
| 0x0112 | PlayerEquip | обе | Визуал, активный слот, факел, ПНВ, шлем |
| 0x0113 | PlayerAnim | обе | Motion id по партициям |
| 0x0114 | PlayerShot | обе | Выстрел: оружие, точка, направление |
| 0x0115 | PlayerGrenade | обе | Граната |
| 0x0116 | PlayerHit | хост → owner | Урон по персонажу игрока |
| 0x0117 | PlayerWounded | owner → хост → всем | Жизненное состояние (alive/wounded/dead/spectating) |
| 0x0118 | PlayerRevive | обе | Запрос/приказ оживления (revive/respawn/spectate/refused) |
| 0x0119 | PlayerDied | обе | Смерть персонажа игрока (релей движка) |
| 0x011A | PlayerRules | хост → всем | Правила выживания (death mode, bleed-out, …) + u8 share_pct |

### Сущности (хост → клиентам, 0x0120–0x012D)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0120 | EntitySpawn | Полное CSE-состояние с фиксированным id |
| 0x0121 | EntityDestroy | Удаление сущности |
| 0x0122 | EntitySwitch | Online/offline переключение с позицией |
| 0x0123 | EntitySnapshot | Пакет снимков объектов (unreliable) |
| 0x0124 | EntityAnim | Motion id NPC/монстров по партициям |
| 0x0125 | EntityEvent | Релей событий движка GE_* |
| 0x0126 | EntityHealth | Здоровье сущности |
| 0x0127 | EntityDied | Смерть сущности |
| 0x0128 | EntityParent | Смена владельца: предмет → новый родитель |
| 0x0129 | EntityState | Обновление CSE-состояния (двери, физика, зоны) |
| 0x012A | EntityLocal | Не-ALife дочерняя сущность (ракета и т.п.): spawn/destroy |
| 0x012B | ItemState | Состояние предмета (патроны, состояние, аддоны, апгрейды) |
| 0x012C | EntitySound | хост → одному клиенту: u8 count, count × NpcSound (u16 object, u8 flags, str path, u16 delay, [u16 bone][u32 mask][vec3][u8 vol]) |
| 0x012D | EntityVisual | хост → всем: u16 object + str visual |

### Запросы клиент → хост и ответы (0x0140–0x014B)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0140 | ReqSpawn | section, parent, position; хост спавнит со своим id |
| 0x0141 | ReqDestroy | Удалить предмет |
| 0x0142 | ReqTake | Поднять / взять из контейнера |
| 0x0143 | ReqDrop | Выбросить |
| 0x0144 | ReqTransfer | Переместить между владельцами/контейнерами, подарки |
| 0x0145 | ReqUse | Съесть/использовать |
| 0x0146 | ReqHit | Заявка удара по NPC/объекту |
| 0x0147 | ReqResult | хост → клиент: принято/отклонено + seq |
| 0x0148 | ReqMoney | u32 seq, i32 delta, u8 cause, u32 ref |
| 0x0149 | ReqContainer | Открыть/закрыть контейнер (общий вид) |
| 0x014A | ReqItemEvent | GE_* над предметом владельца |
| 0x014B | ReqLaunch | Ракета/граната: launcher, rocket, transform, velocity |

### Состояние мира (0x0160–0x0164)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0160 | TimeSync | Время игры |
| 0x0161 | WeatherSync | Погода |
| 0x0162 | Emission | Выброс |
| 0x0163 | ZoneState | Состояние зон |
| 0x0164 | TimeRequest | клиент → хост: u32 минут (сон/пропуск) |

### Квесты, сюжет, PDA (0x0170–0x0179)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0170 | InfoPortion | Инфорация PDA |
| 0x0171 | TaskList | Полный список заданий (тексты/цели считает хост) |
| 0x0172 | TaskUpdate | Обновление задания |
| 0x0173 | MapSpot | Метка на карте |
| 0x0174 | Relation | Репутация/группировка |
| 0x0175 | Progress | Ранг, репутация, статистика |
| 0x0176 | StoryHash | хост → всем каждые 10 с: count + hash по доменам (P5 drift check) |
| 0x0177 | StoryResync | клиент → хост: полные списки по маске домена |
| 0x0178 | IdLease | хост → клиент: u32 epoch, varu n, n × u16 id — аренда id объектов |
| 0x0179 | IdLeaseAck | клиент → хост: возврат id |

### Диалоги и торговля (0x0180–0x0185)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0180 | DialogLock | клиент → хост: захват блокировки разговора |
| 0x0181 | DialogLockResult | Ответ |
| 0x0182 | DialogUnlock | Снятие блокировки |
| 0x0183 | DialogPhrases | хост → клиент: доступные фразы |
| 0x0184 | DialogSelect | клиент → хост: выбранная фраза |
| 0x0185 | TradeOp | Операция торговли |

### Mod-слой coop.sync (0x0190–0x0195)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0190 | MoneyBalance | хост → владельцу: u32 баланс, u32 acked seq, заметка |
| 0x0191 | SyncSet | клиент → хост: изменение своих данных; хост → клиентам: все изменения |
| 0x0192 | SyncFull | хост → клиент: полная копия перед миром (join) |
| 0x0193 | SyncRequest | клиент → хост: RPC к Lua-обработчику хоста |
| 0x0194 | SyncResult | хост → клиент: ответ (ok, result) |
| 0x0195 | SyncCast | хост → клиентам: broadcast (эффекты) |

### Скриптинг и диагностика (0x01A0–0x01B2)

| Значение | Имя | Направление | Назначение |
|---|---|---|---|
| 0x01A0 | ScriptEvent | обе | Lua RPC |
| 0x01A1 | DebugState | хост → всем | Отладочное состояние сервера + личные флаги игроков |
| 0x01B0 | StateDumpRequest | клиент → decider | u16 id[, u8 what]; зеркальная проба |
| 0x01B1 | StateDump | decider → клиент | Эхо-идентичность пробы и вердикт |
| 0x01B2 | OnlineSetComplete | хост → клиент | u32 epoch, u16 level, u32 count, count × u16 id — online set завершён (см. §2.7) |

### Самосинхронизация клиента (0x0130–0x0139)

| Значение | Имя | Назначение |
|---|---|---|
| 0x0130 | EntityHash | хост → всем: дайджест одного бакета ростра, круг каждые 10 с |
| 0x0131 | EntityRoster | хост → спросившему клиенту: строки бакета |
| 0x0132 | EntityResync | клиент → хост: u8 bucket — дайджест разошёлся |
| 0x0133 | EntityTraits | хост: группировка/ранг/репутация NPC |
| 0x0134 | EntitySquad | хост: состав отряда |
| 0x0138 | LampState | хост: varu n, n × {u16 lamp, u8 bits} — лампы |
| 0x0139 | Thunderbolt | хост: str collection, f32 period, f32 duration, u32 seed |

### Чекпоинты, сон, смерть (0x01C0–0x01C7)

| Значение | Имя | Назначение |
|---|---|---|
| 0x01C0 | CheckpointState | хост: u16 персонаж, u8 flags, запись чекпоинта |
| 0x01C1 | CheckpointClaim | клиент: u8 what (палатка/спальник/собрать), vec3 pos |
| 0x01C2 | RestRequest | клиент → хост: u8 op (лечь/встать), u8 hours, u8 forced |
| 0x01C3 | RestState | хост → всем: u8 block, u8 n, n × {u16 char, u8 state, u8 hours}, u8 refused |
| 0x01C4 | RestSleep | хост → каждому спящему: u8 hours |
| 0x01C5 | DeathMarker | хост → всем: u16 персонаж, u16 маркер, u8 drop mode |
| 0x01C6 | NewCharacter | клиент → хост: хардкор, новый персонаж |
| 0x01C7 | MonsterEffect | хост → целевому игроку: u16 монстр, u8 kind, u8 phase, f32 value |

### Split levels: мир ↔ map-сервер (0x01D0–0x01DF)

| Значение | Имя | Назначение |
|---|---|---|
| 0x01D0 | LevelMap | мир: кто на каком уровне, какой сервер ведёт, гейты |
| 0x01D1 | LevelMove | игрок → мир: покинуть уровень (u8 kind, seq) |
| 0x01D2 | LevelMoveResult | мир → игрок: go / together / refused |
| 0x01D3 | LevelFlush | мир → map-сервер: прислать полное состояние |
| 0x01D4 | LevelSnapshot | map-сервер → мир: состояние своих объектов |
| 0x01D5 | LevelEntity | map-сервер → мир: destroy/parent/died/state/item объекта |
| 0x01D6 | LevelXferUp | map-сервер → мир: своя половина передачи владения |
| 0x01D7 | LevelXferDown | мир → map-сервер: его половина (мир повторяет) |
| 0x01D8 | LevelBrain | мир → map-сервер: назначение отрядов смартам |
| 0x01D9 | LevelHash | map-сервер → мир: hash набора id и 32 бакетов |
| 0x01DA | LevelResync | мир → map-сервер: полное состояние по маске бакетов |
| 0x01DB | Tunnel | процесс хоста ↔ map-сервер: игровой пакет игрока в транке |
| 0x01DC | MapServerState | map-сервер → мир: loading/ready/draining/stopped, frame times |
| 0x01DD | MapServerOrder | мир → map-сервер: serve / drain / stop |
| 0x01DE | LoadWait | мир → игроку на экране загрузки: prepared/waiting/enter/cancel |
| 0x01DF | LoadReady | игрок → мир: экран загрузки поднят для epoch |

### Журнал map-сервера (0x01E0–0x01E1)

| Значение | Имя | Назначение |
|---|---|---|
| 0x01E0 | LevelJournal | map-сервер → мир: u32 seq, u16 n, n × {u8 op, varu len, body} |
| 0x01E1 | LevelJournalAck | мир → map-сервер: u32 upto, отказы, блок id |

### Транспорт (0x01F0–0x01F3)

| Значение | Имя | Назначение |
|---|---|---|
| 0x01F0 | VehicleReq | игрок → decider: u8 op (enter/exit/switch), u16 car, u8 seat |
| 0x01F1 | VehicleSeat | decider: u16 car, u8 seat, u16 character, u8 op, u8 reason, [3×f32] |
| 0x01F2 | VehicleInput | водитель → decider: u16 car, u8 seq, u16 held, u8 edges, [i16 yaw, i16 pitch] |
| 0x01F3 | VehicleState | decider → всем уровня: u16 car, u8 flags, u8 rpm, i8 gear, u8 health, u8 fuel, u8 damage |

---

## 2. Побайтовые эталоны

Все hex-дампы ниже **выведены инструментом `packet_dump`** (§4), собранным из портированного ядра
apple; сборка того же инструмента из engine-b73 даёт побайтово тот же вывод (§5). Значения ников,
ключей, координат, id — **синтетические**, детерминированные; структура полей — из кода b73.

### 2.1 Hello (0x0001), клиент → хост

Поля по `HelloMsg::write` (`coop_protocol.cpp:549–559`):
`u32 protocol, str build_id, u64 content_fp, bytes key[16], str nick, u8 role, bytes token[16], ContentRules rules`.

```
тип  тело
01 00 25 00 00 00 03 62 37 33 88 77 66 55 44 33
22 11 a0 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d
0e 0f 0b 53 74 61 6c 6b 65 72 5f 4d 61 63 00 00
00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
00                                              (65 байт)
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `01 00` | тип Msg::Hello (u16 LE) |
| 0x02 | `25 00 00 00` | u32 protocol = 37 (0x25) |
| 0x06 | `03` | varu длина build_id = 3 |
| 0x07 | `62 37 33` | "b73" (синтетический) |
| 0x0A | `88 77 66 55 44 33 22 11` | u64 content_fp (синтетический) |
| 0x12 | `a0 01 … 0f` (16 байт) | ключ игрока PlayerKey (синтетический) |
| 0x22 | `0b` | varu длина ника = 11 |
| 0x23 | `53 74 … 63` | "Stalker_Mac" (синтетический) |
| 0x2E | `00` | u8 role = 0 (kHelloRolePlayer) |
| 0x2F | `00` × 16 | token — нули для игрока |
| 0x3F | `00` | varu \|rules.local\| = 0 |
| 0x40 | `00` | varu \|rules.check\| = 0 |

Хост читает protocol **первым** (`Session::host_hello`), поэтому Hello чужого протокола любой длины
получает Reject/ProtocolMismatch ещё до разбора хвоста.

### 2.2 Welcome (0x0002) — ответ хоста на Hello

Поля по `WelcomeMsg::write` (`coop_protocol.cpp:589–598`):
`u32 slot, u64 session_token, str host_nick, u32 max_players, u32 world_epoch, u8 flags, u8 mode`.

```
02 00 01 00 00 00 0d f0 fe ca ef be ad de 08 48
6f 73 74 5f 57 69 6e 08 00 00 00 2a 00 00 00 01
01                                              (33 байта)
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `02 00` | тип Msg::Welcome |
| 0x02 | `01 00 00 00` | u32 slot = 1 (слот клиента) |
| 0x06 | `0d f0 fe ca ef be ad de` | u64 session_token (синтетический) |
| 0x0E | `08` | varu длина = 8 |
| 0x0F | `48 6f 73 74 5f 57 69 6e` | "Host_Win" (синтетический ник хоста) |
| 0x17 | `08 00 00 00` | u32 max_players = 8 |
| 0x1B | `2a 00 00 00` | u32 world_epoch = 42 |
| 0x1F | `01` | u8 flags = HostSeatPlays |
| 0x20 | `01` | u8 mode = SessionMode::Coop |

Ридер проверяет: флаги без неизвестных бит, mode ∈ {Coop, Server} и согласованность
mode ↔ flags (`session_mode_of_seat`, `coop_protocol.cpp:600–619`).

### 2.3 Chat (0x0009)

Две формы (`coop_session.cpp:1942–1989`, `:3052–3067`):
- клиент → хост: тело = `str text`;
- хост → всем (релей): тело = `u32 from` + `str text`.

```
клиент → хост (16 байт):
09 00 0d 70 72 69 76 65 74 20 69 7a 20 4d 61 63

хост → всем (20 байт):
09 00 01 00 00 00 0d 70 72 69 76 65 74 20 69 7a 20 4d 61 63
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `09 00` | тип Msg::Chat |
| 0x02 | `0d` | varu длина текста = 13 |
| 0x03 | `70 72 … 63` | "privet iz Mac" (синтетический текст; kMaxChatBytes, sanitize) |
| (релей) 0x02 | `01 00 00 00` | u32 from — слот отправителя; дальше текст с 0x06 |

### 2.4 Bye (0x0004)

Тело = `str reason` (`graceful_close`, `coop_session.cpp:2365–2378`; чтение `handle_bye`, `:1739–1741`).

```
04 00 07 6c 65 61 76 69 6e 67   (10 байт)
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `04 00` | тип Msg::Bye |
| 0x02 | `07` | varu длина = 7 |
| 0x03 | `6c 65 61 76 69 6e 67` | "leaving" (синтетическая причина) |

### 2.5 PeerList (0x0008)

Сборка хоста (REPLICA в инструменте; контракт `coop_protocol.h:409`, записи —
`PeerListEntry::write`, `coop_protocol.cpp:621–627`):
`varu n, n × (u32 slot, str nick, u32 key_hash, u8 flags), varu d, d × (u32 slot, str reason)`.

```
08 00 02 00 00 00 00 08 48 6f 73 74 5f 57 69 6e
78 56 34 12 00 01 00 00 00 0b 53 74 61 6c 6b 65
72 5f 4d 61 63 f0 de bc 9a 00 01 03 00 00 00 07
74 69 6d 65 6f 75 74                            (55 байт)
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `08 00` | тип Msg::PeerList |
| 0x02 | `02` | varu n = 2 записи |
| 0x03 | `00 00 00 00` | slot 0 (хост) |
| 0x07 | `08` + 8 байт | "Host_Win" |
| 0x10 | `78 56 34 12` | u32 key_hash (синтетический) |
| 0x14 | `00` | u8 flags |
| 0x15 | `01 00 00 00` | slot 1 |
| 0x19 | `0b` + 11 байт | "Stalker_Mac" |
| 0x25 | `f0 de bc 9a` | u32 key_hash |
| 0x29 | `00` | flags |
| 0x2A | `01` | varu d = 1 ушедший |
| 0x2B | `03 00 00 00` | u32 slot ушедшего = 3 |
| 0x2F | `07` + 7 байт | причина "timeout" |

### 2.6 PlayerState (0x0110) — перемещение/позиция, 20 Гц, Lane::Unreliable

REPLICA по `players::State::write` (`engine-b73/src/xrGame/coop/coop_players.cpp:227–242`),
снаружи `u16 avatar` (`coop_players.cpp:148`, `:162`):

`u16 avatar, u32 time_ms, vec3 pos, vec3 vel, angle16 body_yaw, angle16 torso_yaw,
angle16 normalize(torso_pitch), u16 (mstate & 0xffff), u32 legs, u32 torso, u32 head,
u8 active_slot, u16 active_item, instrument::State` (`coop_instrument.h:34–37`:
`u8 kind, u8 phase, u8 track, u32 serial, u32 age_ms, u32 phase_ms, u32 duration_ms`).

`vec3` = 3 × f32 (x, y, z) LE; `angle16` = радианы, квантованные в u16 поверх [0, 2π)
(`coop_wire.cpp:24–34`).

```
10 01 02 01 e8 03 00 00 00 00 c0 3f 00 00 00 00
00 00 10 c0 00 00 00 00 00 00 00 00 00 00 60 40
00 40 00 00 ab 0a 01 00 64 00 00 00 c8 00 00 00
2c 01 00 00 01 bc 0a 00 00 00 00 00 00 00 00 00
00 00 00 00 00 00 00 00 00 00                   (74 байта)
```

| Офсет | Байты | Поле |
|---|---|---|
| 0x00 | `10 01` | тип Msg::PlayerState (0x0110) |
| 0x02 | `02 01` | u16 avatar = 0x0102 (host numbering, синтетич.) |
| 0x04 | `e8 03 00 00` | u32 time_ms = 1000 (часы отправителя) |
| 0x08 | `00 00 c0 3f` | f32 pos.x = 1.5 |
| 0x0C | `00 00 00 00` | f32 pos.y = 0.0 |
| 0x10 | `00 00 10 c0` | f32 pos.z = −2.25 |
| 0x14 | `00 00 00 00` | f32 vel.x = 0 |
| 0x18 | `00 00 00 00` | f32 vel.y = 0.0 |
| 0x1C | `00 00 60 40` | f32 vel.z = 3.5 |
| 0x20 | `00 40` | angle16 body_yaw = 0x4000 (π/2 → 16384/65536) |
| 0x22 | `00 00` | angle16 torso_yaw = 0 |
| 0x24 | `ab 0a` | angle16 torso_pitch = 0x0AAB (≈ −15°, после normalize → [0,2π)) |
| 0x26 | `01 00` | u16 mstate = 1 (движение) |
| 0x28 | `64 00 00 00` | u32 legs = 100 (синтетич. MotionID) |
| 0x2C | `c8 00 00 00` | u32 torso = 200 |
| 0x30 | `2c 01 00 00` | u32 head = 300 |
| 0x34 | `01` | u8 active_slot = 1 |
| 0x35 | `bc 0a` | u16 active_item = 0x0ABC (host numbering) |
| 0x37 | `00` × 19 | instrument::State — все нули (инструмент не играется) |

Ридер на хосте игнорирует заявленный avatar (берёт proxy из аутентифицированного пира),
проверяет конечность координат, скорость ≤ 100 м/с и принадлежность боксу уровня
(`coop_players.cpp:144–165`, `:244–274`).

### 2.7 OnlineSet/Join-цепочка

Порядок (все Reliable, кроме PlayerState): `Hello (2.1)` → `Welcome (2.2)` →
`ContentRules`/`ContentFp` (сравнение контента) → `PeerList (2.5)` → `JoinRequest` →
`WorldBlob` (bulk: BlobBegin/BlobChunk/BlobEnd) → `WorldLoaded` → `JoinComplete` →
`OnlineSetComplete`.

- **JoinRequest (0x0100)** — пустое тело, пакет = только тип:
  ```
  00 01   (2 байта)
  ```
  (`coop_join.cpp:593`: `session().send(kHostPeer, Lane::Reliable, Msg::JoinRequest, Writer())`)

- **OnlineSetComplete (0x01B2)** — `OnlineSetCompleteMsg::write` (`coop_protocol.cpp:15–26`):
  `u32 epoch, u16 level, u32 count, count × u16 id`:
  ```
  b2 01 07 00 00 00 01 00 03 00 00 00 10 00 11 00 12 00   (18 байт)
  ```
  | Офсет | Байты | Поле |
  |---|---|---|
  | 0x00 | `b2 01` | тип Msg::OnlineSetComplete (0x01B2) |
  | 0x02 | `07 00 00 00` | u32 epoch = 7 (синтетич.) |
  | 0x06 | `01 00` | u16 level = 1 (game graph level id) |
  | 0x08 | `03 00 00 00` | u32 count = 3 |
  | 0x0C | `10 00 11 00 12 00` | u16 id × 3 (authority numbering, синтетич.) |

- **BlobBegin (0x0005)**, bulk, сборка `coop_session.cpp:2138–2142`, чтение `:2000–2004`:
  `u32 id, u32 kind, u64 total, u32 crc32, u32 epoch`; BlobChunk = `u32 id` + кусок (bulk).

---

## 3. Инварианты endian/alignment: MSVC (Win x64, LLP64) vs clang (macOS ARM64, LP64)

Wire-слой (`coop_wire.h/.cpp`) — **ручная побайтовая сериализация LE**, без привязки к
ни выравниванию, ни к нативной ширине типов. Ниже все места, где отличие компиляторов/ABI
в принципе могло бы проявиться.

| # | Место | Код | Риск | Вывод |
|---|---|---|---|---|
| 1 | `Writer::put_le` — все u16/u32/u64/i32/f32 | `coop_wire.h:96–103` — запись по байтам `v >> 8*i`, рост буфера через `resize` | ширина `U` фиксирована типом параметра (uint16_t и т.д.) | **безопасно** |
| 2 | `Reader::u16/u32/u64` | `coop_wire.cpp:58–87` — сборка `p[i] << 8*i` | нетreinterpret/alignas | **безопасно** |
| 3 | `f32` | `coop_wire.h:29–35` (запись), `coop_wire.cpp:94–100` (чтение) — `memcpy` битов в/из `uint32_t`, `static_assert(sizeof(float)==4)` | IEEE-754 single на обеих платформах | **безопасно** |
| 4 | `varu` (LEB128) и `str` | `coop_wire.h:38–46`, `coop_wire.cpp:102–140` | `s.size()` — `size_t` (4 байта MSVC / 8 clang) **преобразуется в `uint64_t` по значению**; LEB128 от значения, не от памяти | **безопасно** |
| 5 | `angle16` | `coop_wire.cpp:24–34`: `const long q = std::lround(...)` | `long` = 4 байта (MSVC) / 8 байт (clang): после `fmod` до [0, 2π) значение ≤ 65537, усекается в `u16(q & 0xFFFF)` — ширина не влияет. Формально `lround` за пределами диапазона `long` UB, но диапазон мал | **безопасно** (низкий формальный риск; то же в `coop_vehicle_rules.h:446`, `coop_vehicle_state_rules.h:69`) |
| 6 | `enum class Msg : uint16_t` | `coop_protocol.h:46` | базовый тип зафиксирован явно | **безопасно** |
| 7 | Остальные wire-enum'ы | `Lane : uint8_t` (`coop_protocol.h:37`), `SessionMode : uint8_t` (`:342`), `RejectReason : uint8_t` (`:263`), `MsgSender : uint8_t` (`:252`), `NpcSound::Flags : uint8_t` (`:533`), `WelcomeMsg::Flags : uint8_t` (`:362`) | все с явным базовым типом; нефиксированные enum'ы на провод не попадают (пишутся `w.u8(static_cast<uint8_t>(…))`: `coop_protocol.cpp:597, 648`) | **безопасно** |
| 8 | Выравнивание структур / memcpy структур целиком | grep по xrCoop: `w.bytes(&<структура>)` — 0 совпадений; `#pragma pack` — 0; bit-fields — 0. На провод идут только поля по одному; «сырые» байты — только `uint8_t[16]` (token, PlayerKey) | нечему разъехаться | **безопасно** |
| 9 | `bool` на провод | пишется как `u8`/`boolean` (`coop_wire.h:36`) | 1 байт, значение 0/1 | **безопасно** |
| 10 | `size_t` в счётчиках на проводе | `write_manifest` → `w.varu(m.size())` (`coop_protocol.cpp:511`); `OnlineSetComplete` → `w.u32(uint32_t(ids.size()))` (`:23`); `AvatarList` → `u8(min(size, kMaxPeerSlots))` (`:674`) | везде явное приведение/по значению | **безопасно** |
| 11 | **`size_hash(long)`** | engine-b73 `coop_manifest.h:62–66, 202–218`: FNV-1a64 по **сырым байтам `long`** | **ОПАСНО в engine-b73**: LLP64 `long`=4 байта, LP64 `long`=8 → тот же файл даёт другой `e.hash` → другой `content_fp` → ложный ContentMismatch на кросс-платформенном join | **исправлено в apple** (NET-01): `apple/src/xrCoop/coop_manifest.h:60–72` — `size_hash(uint32_t)`, FNV по 4 байтам LE, вызов `:229` режет `uint32_t(size)` |
| 12 | `wchar_t`/`std::wstring` в manifest (Prebuild::walk) | engine `coop_manifest.h:98` | не на проводе (хэши путей считаются после нормализации); на macOS `wchar_t`=4 байта против 2 на Win | **безопасно для пакетов**; в apple шаблонизировано по `CharT` (`apple coop_manifest.h:105–112`) |
| 13 | `uintptr_t`/указатели на проводе | grep: отсутствуют | — | **безопасно** |

Итог: **все места, реально попадающие на провод, безопасны**; единственная ловушка была в
hash манифеста (NET-01), и она в порте закрыта. Порядок байтов, ширины и выравнивание на wire
полностью определяются кодом `coop_wire`, а не ABI платформы.

Дополнительно, compile-time гарантии: `packet_dump_main.cpp` содержит `static_assert` на
`sizeof(float)==4`, фиксированные ширины и базовые типы `Msg/Lane/SessionMode/RejectReason`
(падение сборки при любом отступлении от контракта).

---

## 4. Мини-инструмент `packet_dump`

Файл: `apple/src/xrCoop/tests/packet_dump_main.cpp` (НЕ добавлен в CMakeLists сознательно —
в apple работает другой агент; собирается вручную теми же флагами, что smoke-тест).
Инструмент сериализует сообщение по имени из CLI и печатает hexdump + плоскую hex-строку.

Сборка и запуск (проверено на этой машине):

```sh
clang++ -std=c++17 -Wall -Wextra -arch arm64 \
  -I apple/src/xrCoop \
  apple/src/xrCoop/tests/packet_dump_main.cpp \
  apple/src/xrCoop/coop_wire.cpp \
  apple/src/xrCoop/coop_protocol.cpp \
  apple/src/xrCoop/coop_content_rules.cpp \
  -o /tmp/packet_dump

/tmp/packet_dump                      # список имён
/tmp/packet_dump hello welcome chat chat_relay bye peerlist playerstate \
                joinrequest onlinesetcomplete
```

Поддержанные сообщения: `hello`, `welcome`, `chat` (клиент→хост), `chat_relay` (хост→всем),
`bye`, `peerlist`, `playerstate`, `joinrequest`, `onlinesetcomplete`.
Данные синтетические, но детерминированные — вывод воспроизводим байт в байт; он и есть
эталон §2. Для Chat/Bye/PeerList/PlayerState инструмент reproduces wire-форму поля за полем
(помечено `REPLICA` с точными ссылками на строки engine-кода), т.к. единого `write()` для них
в ядре нет (Chat/Bye/PeerList собираются в Session, State живёт в xrGame).

Назначение: сверка с реальным Windows-хостом b73 — снять дамп с его трафика (или лога) и
сравнить побайтово; расхождение сразу локализуется по офсетам §2.

---

## 5. Побайтовая сверка apple ↔ engine-b73

Метод: один и тот же `packet_dump_main.cpp` собран дважды — против порта
(`-I apple/src/xrCoop` + три .cpp порта) и против эталона
(`-I engine-b73/src/xrCoop` + те же три .cpp из engine-b73). Выводы обоих прогонов
(9 сообщений, все плоские hex-строки) сравнены `diff` и md5.

```
$ diff /tmp/dump_engine.txt /tmp/dump_apple.txt && echo MATCH
MATCH
$ md5 /tmp/dump_engine.txt /tmp/dump_apple.txt
MD5 (/tmp/dump_engine.txt) = 3c02a301cd56a561b4d0d4ec02608eed
MD5 (/tmp/dump_apple.txt)  = 3c02a301cd56a561b4d0d4ec02608eed
```

**Результат: побайтовое совпадение по всем 9 эталонным сообщениям.** Подтверждается и
исходной проверкой: файлы wire-слоя между деревьями идентичны (`diff -q` пусто):
`coop_wire.h`, `coop_wire.cpp`, `coop_protocol.h`, `coop_protocol.cpp`,
`coop_content_rules.h/.cpp`, `coop_ids.h`, `coop_instrument.h`, `coop_validate.h`,
`coop_text.h`, `coop_limits.h`. Отличаются только `coop_session.cpp` (крипто-вызовы
SEC-01, не на проводе) и `coop_manifest.h` (NET-01, влияет на **значение** content_fp,
не на кодирование пакетов).

Вывод для М2: Mac-клиент, использующий сериализацию порта, гарантированно строит и читает
те же байты, что Windows-хост b73, для всего, что выражено через `Writer`/`Reader` и
структуры `coop_protocol`. Остаётся только live-сверка с реальным хостом (инструмент §4).

---

## 6. Что осталось для закрытия М2

1. Live-тест: Mac-клиент ↔ Windows-хост b73 через RayLink (Hello/Welcome/PeerList/Join-цепочка,
   Chat, PlayerState) со сверкой дампов `packet_dump` против фактического трафика.
2. Золотые файлы: сохранить вывод `packet_dump` как golden-хексы в тесты порта (после М3,
   когда tests/ в apple стабилизируется).
3. NET-01 остаётся обязательным: без него content_fp Mac-клиента никогда не сойдётся с Windows-хостом.
