# M5: поставка .app (REL-01) — пайплайн упаковки RayLink для macOS ARM64

Скрипт: `tools/package-m5.sh` (эталонная копия в репо apple; точка входа проекта — `../package-m5.sh`,
тонкая обёртка). Ветка `raylink-b73`. Коммит: `build(packaging): add M5 .app packaging pipeline (REL-01)`.

Статус на 2026-12-19: пайплайн готов и проверен в режимах `--dry-run` и `--no-binaries` (см. §5).
Бинарников ещё нет — M1-A ждёт установки Xcode; после зелёной сборки поставка собирается одной командой.

## 1. Команда запуска

```bash
# после зелёной M1-A (build-m1a.sh):
~/Projects/raylink-mac/package-m5.sh            # = apple/tools/package-m5.sh

# флаги:
#   --dry-run        все шаги, кроме копирования данных и бинарников; печатает план
#   --no-binaries    ставит данные и каркас .app без движка (можно до M1-A)
#   --skip-data      не трогать уже поставленный staging/Anomaly (повторные прогонки бандла)
#   --stage DIR      другой staging-каталог (по умолчанию <root>/staging-m5)
#   --no-sign        без ad-hoc codesign
#   --engine-overlay ДОП. слой engine-b73/gamedata поверх overlay порта (по умолчанию ВЫКЛ, §3)
#   --clean          удалить staging перед работой
```

Переменные окружения (автодетект в шапке скрипта): `RAYLINK_ROOT`, `ANOMALY_DIR`, `COOP_DIR`,
`ENGINE_DIR`, `APPLE_DIR`, `BUILD_PRESET` (по умолчанию `macos-arm64`), `ANOMALY_APP` (готовый
`anomaly.app`), `RAYLINK_BUNDLE_ID`.

## 2. Структура поставки

```text
staging-m5/
├── RayLink.app/
│   └── Contents/
│       ├── Info.plist              CFBundleExecutable=anomaly, CFBundleIdentifier=com.andriishafar.anomaly,
│       │                           CFBundleShortVersionString=0.73.0, CFBundleVersion=73,
│       │                           LSMinimumSystemVersion=14.0, NSHighResolutionCapable, gamepad, games-category
│       ├── PkgInfo                 APPL????
│       ├── MacOS/
│       │   └── anomaly             движок (M1-A: build/macos-arm64/src/Platform/App/anomaly.app/Contents/MacOS/*)
│       └── Resources/
│           ├── AppIcon.icns        из build/<preset>/app_icon/AppIcon.icns; иначе генерируется из
│           │                       platform/icon/fallback.png (sips+iconutil, без Xcode)
│           └── overlay/            Monolith-overlay порта (apple/gamedata, 177 файлов) — упаковывается
│                                   оболочкой в monolith_overlay.db0 при старте (Platform/Apple/Overlay.cpp)
├── Anomaly/                        корень игровых данных = копия anomaly/ (Anomaly 1.5.3, 16 GiB)
│   ├── fsgame.ltx, db/, bin/, appdata/, tools/ …
│   └── gamedata/                   + слой Coop Core (coop-b73/gamedata, 423 файла: 215 .script,
│                                   configs/coop_*.ltx, UI, текстуры) — поверх стокового gamedata
├── README-MAC.txt                  настройка data root (3 способа, §4)
└── package-m5-report/
    ├── coop-compat-audit.txt       аудит платформенных путей (§6)
    ├── bundle-verify.txt           file/lipo/otool -L  (после M1-A)
    └── bundle-manifest.txt         SHA-256 бинарников и Info.plist (после M1-A)
```

## 3. Приоритеты gamedata-слоёв (и почему engine-слой b73 выключен)

Модель apple-порта (src/Platform/Apple/Shell.mm): движок монтирует `Resources/overlay` как
`monolith_overlay.db0`, затем `db/`, затем свободный `gamedata/` data root — **loose gamedata
всегда выигрывает**. Соответствие Windows-установке b73 (fomod/ModuleConfig.xml):

| Windows-часть (MO2/fomod) | macOS-эквивалент | Приоритет |
|---|---|---|
| `Anomaly Coop - Engine\bin\AnomalyCoopDX11AVX.exe` | `Contents/MacOS/anomaly` | — |
| `Anomaly Coop - Engine\gamedata` (engine-b73/gamedata, 156 ф.) | overlay в бандле | ниже loose |
| `Anomaly Coop - Core\gamedata` (coop-b73/gamedata, 423 ф.) | `staging-m5/Anomaly/gamedata` (loose) | **высший** |

engine-b73/gamedata оказался **подмножеством по путям** apple/gamedata (156/156; 140 файлов
байт-в-байт, 16 — старее: в apple-версиях LuaJIT-гарды `if jit then …`, RegisterScriptCallback
API и др.). Наложение слоя b73 на overlay порта — регресс, поэтому по умолчанию копируется
только apple/gamedata; `--engine-overlay` включает старое поведение осознанно.

Слои Core поверх стока не конфликтуют по регистру имён (проверено: 0 case-коллизий) — важно для
APFS в case-insensitive режиме.

## 4. Первый запуск (ТЗ, сценарий 01; DATA-01)

Data root по умолчанию — `~/Documents/Anomaly`; поставка лежит рядом с .app, поэтому один раз:

1. выбрать папку в лаунчере (первый экран приложения), или
2. `defaults write com.andriishafar.anomaly AnomalyDataRoot "<abs path>/staging-m5/Anomaly"`, или
3. `./RayLink.app/Contents/MacOS/anomaly --data-root "<abs path>/staging-m5/Anomaly"`.

Профили, сейвы и логи — отдельно в `~/Library/Application Support/Anomaly` (DATA-01), кэши —
в `~/Library/Caches/Anomaly`. Смена сборки/удаление .app данные не трогает. Мультиплеер: UDP 27960.

## 5. Что проверено (dry-run / no-binaries, без Xcode)

- автодетект источников: anomaly/ (16 GiB, 95 файлов), coop-b73/gamedata (423), engine-b73/gamedata
  (156), apple/gamedata (177), версия b73 из `src/xrCore/raylink_build.h` → 0.73.0;
- `--dry-run`: полный план без копирования, 2 прогона подряд (идемпотентность), exit 0;
- `--no-binaries` (реальный прогон на синтетическом мини-источнике): rsync-дельта данных, слой
  Core поверх gamedata, каркас .app, `plutil -lint` Info.plist = OK (все ключи на месте, включая
  CFBundleIconFile), AppIcon.icns из build-дерева, README, аудит-отчёт; 2 прогона подряд без
  расхождений;
- case-коллизии сток ↔ Core: 0; перекрытие overlay ↔ engine-слой: посчитано и задокументировано.

## 6. Аудит coop_compat_* на платформенные пути

Область: все `*compat*` файлы coop-b73/gamedata (5×`coop_compat_*.ltx` + 3×`*_compat*.script`).
Паттерны: обратные слэши, дисковые пути `X:\`, реестр (HKEY/HKLM/Reg*), GetModuleFileName, LoadLibrary.

**Итог: 4 проблемных места** (полный список — `package-m5-report/coop-compat-audit.txt`):

| Файл | Строки | Что | Оценка |
|---|---|---|---|
| `scripts/coop_npc_compat.script` | 402, 404, 537, 539 | `info.source:lower():gsub("/", "\\")` и сравнение `"\\" .. file` — нормализация разделителя под виндовые пути движка | low: пути движка/манифеста на macOS по-прежнему пишутся с `\` (решение NET-01 в m0-platform-deps.md §4.2), нормализация остаётся корректной; сверить при M3-интеграции |

По всему coop-слою (контекст): 47 файлов / 130 строк с обратными слэшами — практически все это
`gsub`-нормализация и LTX-пути в формате движка (ожидаемо по NET-01); 3 «дисковых» упоминания —
только комментарии (`coop_route_stock.ltx:6` — команда сборки GAMMA, `mod_system_coop.ltx:92` —
примечание дизайнера, `st_coop_debug.xml:344` — `\n` в тексте интерфейса, ложное срабатывание);
реестр — 0 реальных вызовов (единственный хит — ложный: `LaunchKey` содержит `hKey`).

Вывод: блокирующих платформенных зависимостей в gamedata-слое коопа нет.

## 7. Что досыпается после зелёной M1-A

1. `cmake --build --preset macos-arm64` (build-m1a.sh) → `apple/build/macos-arm64/src/Platform/App/anomaly.app`
   (таргет `anomaly`, MACOSX_BUNDLE, всё статически — модули вшиты, см. src/Platform/App/CMakeLists.txt).
2. `package-m5.sh` — скрипт сам находит бандл (пресет-путь → новейший `anomaly.app` в apple/build),
   копирует `Contents/MacOS/*` (динамические библиотеки подхватятся автоматически), делает:
   - `file -L` + `lipo -archs` (проверка arm64, REL-01) → `bundle-verify.txt`;
   - `otool -L` — список внешних зависимостей → туда же;
   - ad-hoc `codesign --force --deep --sign -` (best-effort, статус подписи — см. §8);
   - SHA-256 манифест → `bundle-manifest.txt`.
3. Реальный прогон rsync 16 GiB (первый ~минуты, дальше дельта).

Если CMake-инсталл-таргет понадобится, его место — `cmake/InstallRayLink.cmake` (не создан:
скриптовый пайплайн покрывает M5; корневой CMakeLists.txt по условию задачи не редактируется).

## 8. Подпись (REL-01)

Пакет подписывается ad-hoc (`codesign -s -`): годится для локального запуска на машине сборки
без Gatekeeper-крана. Для переноса на другой Mac: после копирования снять карантин
`xattr -dr com.apple.quarantine RayLink.app` либо переподписать ad-hoc заново. Распространяемая
подпись Developer ID — вне объёма M5. Глобальное отключение Gatekeeper не требуется и не рекомендуется.

## 9. Приёмка Т10 (черновик чек-листа)

- [ ] чистая сборка по §1 с нуля (другой `--stage`);
- [ ] копирование `staging-m5` в каталог с пробелами, запуск .app оттуда;
- [ ] переименовать/временно убрать `Anomaly/` → запуск → диагностика отсутствия данных в лаунчере,
      восстановление пути; профили в `~/Library` не затронуты;
- [ ] `file`/`otool -L` из `bundle-verify.txt`: arm64, нет путей каталога разработчика;
- [ ] SHA-256 в `bundle-manifest.txt` совпадает после повторной сборки.
