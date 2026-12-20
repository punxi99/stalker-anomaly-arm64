# STALKER Anomaly на Mac с нуля

Пошаговая инструкция: собрать и запустить S.T.A.L.K.E.R. Anomaly 1.5.3 на Apple Silicon
нативно (без Wine) из ветки `raylink-b73`, а затем при желании — удалить всё.

Проверено на macOS 27.2.1, Apple M4 Pro (12 ядер, 16 GPU-ядер, 24 ГБ), Xcode 27.3.

---

## 0. Что получится

- Нативное приложение `RayLink.app` (C++/Metal + SwiftUI-лаунчер), без эмуляции Windows.
- Движок: RayLink Engine b73 — форк X-Ray Monolith (Modded Exes MT-TEST) поверх X-Ray 1.6,
  игра — Anomaly 1.5.3.
- Работает одиночная игра и кооп (сеть RayLink, протокол 37).

---

## 1. Что нужно

| | требование |
|---|---|
| Железо | Mac на Apple Silicon (M1 и новее) |
| macOS | 14 или новее (проверено на 27.2) |
| Xcode | полный Xcode из App Store, не только Command Line Tools |
| Инструменты | CMake ≥ 3.28, Ninja, Git, Python 3 |
| Диск | ~25 ГБ: копия игры 17 ГБ + сборка ~7 ГБ |

```bash
xcode-select -p                     # должен указать на Xcode.app
brew install cmake ninja git python3
```

Игра: **чистая установка S.T.A.L.K.E.R. Anomaly 1.5.3** (официальная раздача Anomaly Team:
ModDB / Discord проекта). В корне установки обязаны быть:

```
Anomaly/
├── db/           # архивы игры
├── gamedata/     # скрипты, конфиги
└── fsgame.ltx
```

Оригинальный Call of Pripyat для Anomaly не нужен — она standalone.

---

## 2. Код

```bash
git clone --branch raylink-b73 https://github.com/punxi99/stalker-anomaly-arm64.git raylink-mac
cd raylink-mac
```

Клонировать нужно именно `git clone`: в репозитории закреплены сабмодули
(SDL, openal-soft, LuaJIT, ogg/vorbis/theora, SPIRV-Cross, vkd3d, sse2neon, libarchive, xz).

---

## 3. Данные игры

Один раз, до первой сборки:

```bash
tools/raylink-mac.sh data "/абсолютный/путь/к/Anomaly"
```

Скрипт копирует установку в `build/raylink/Anomaly` (на APFS — клоном, без дублирования
архивов), сверху накладывает `gamedata` из закреплённого коммита RayLink-Coop
(`070dc7d5`, b73) и отказывается перезаписывать уже существующий каталог.
Исходная установка не меняется.

---

## 4. Сборка и запуск

```bash
tools/raylink-mac.sh build          # полная сборка: ~1976 единиц трансляции
open build/raylink/RayLink.app
```

- Параллелизм: `JOBS=8 tools/raylink-mac.sh build` (по умолчанию 5).
- Первая сборка занимает десятки минут; повторная после правки нескольких файлов —
  **2–3 минуты** (проверено: 1232 цели, 2 мин 34 с).
- Скрипт собирает цель `anomaly`, затем упаковывает и подписывает приложение ad-hoc
  (`codesign --sign -`) и кладёт в `build/raylink/RayLink.app`.
- Рабочее приложение вне каталога сборки скрипт **не** подменяет: если нужен отдельный
  ярлык, скопируйте бандл и подпишите заново.

Запуск без Finder, с явными путями (удобно для скриптов и замеров):

```bash
"build/raylink/RayLink.app/Contents/MacOS/anomaly" \
    --data-root "$PWD/build/raylink/Anomaly"
```

Если первый запуск блокирует Gatekeeper:

```bash
xattr -dr com.apple.quarantine build/raylink/RayLink.app
```

---

## 5. Где лежат сохранения и настройки

| что | путь |
|---|---|
| профиль, сейвы, `user.ltx` | `~/Library/Application Support/Anomaly` |
| кэш шейдеров и Lua | `~/Library/Caches/Anomaly` |
| логи оболочки | `~/Library/Logs/Anomaly/anomaly-shell.log` |
| лог движка | `~/Library/Logs/Anomaly/anomaly-engine.log` |

Изолированный запуск (не трогает основной профиль):

```bash
ANOMALY_STATE_ROOT=/tmp/anomaly-test \
ANOMALY_DATA_ROOT="$PWD/build/raylink/Anomaly" \
build/raylink/RayLink.app/Contents/MacOS/anomaly
```

`ANOMALY_STATE_ROOT` переносит `Application Support/Anomaly`, `Caches` и `Logs` в указанный
каталог; `ANOMALY_MODS_ROOT` отдельно управляет папкой модов.
Перед сменой ревизии движка сохраните копию сохранений.

---

## 6. Графика и производительность

Приложение применяет профиль устройства `mac-pro`: два режима — **Quality** и **Performance**,
плюс независимое **разрешение рендера 35–100 %**. Настройки профиля перекрывают `user.ltx`;
для экспериментов есть `--graphics-profile none` и `--unlocked-graphics`.

Замеры на M4 Pro (Cordon, 3024×1670, без модов):

| место | fps | GPU-загрузка |
|---|---|---|
| поле | 109–111 | 70–80 % |
| деревня новичков | 98–105 | 100 % |

Кадр при 3024×1670: 17,6 мс GPU, из них **80 % — фрагментная часть** (пиксели), 13 % —
вершины, 6 % — compute. Тяжелее всего: освещение и тени (47 % кадра), combine-шейдинг (27 %),
пост-обработка (15 %).

Что реально влияет (измерено, не по ощущениям):

| настройка | эффект |
|---|---|
| `r__geometry_lod 0.6` | **−1,5 мс** GPU — самый крупный рычаг |
| `r2_detail_bump off` | −0,3 мс |
| `r__detail_density 0.2`, `r__detail_radius 40` | в пределах шума в деревне, заметно на траве |
| `r2_sun_details off` | в пределах шума |
| `r2_ls_bloom_fast on` | **+10 мс** — не включать |
| размер shadow map | только флагом командной строки `-smap1024`, консольная команда не работает |

Общий множитель — разрешение рендера: фрагментная часть линейна по числу пикселей.

---

## 7. Диагностика

Логи пишутся в `~/Library/Logs/Anomaly/`. Раз в 10 секунд в `anomaly-shell.log` появляются
строки с fps, временем CPU-кадра, GPU-временем, числом дровколов и гистограммой интервалов
кадров — по ним видно, ограничен ли кадр процессором или GPU.

Запуск без окна (для замеров, не мешает работе за машиной):

```bash
build/raylink/RayLink.app/Contents/MacOS/anomaly \
    --data-root "$PWD/build/raylink/Anomaly" \
    --script timeline.script --exit-after 90 \
    --unattended --size 1662x1080
```

Формат таймлайна: `секунды команда аргументы`, команды `console`, `key`, `keydown`, `keyup`,
`waitlevel`, `log`, `mark`, `quit`. Пример: загрузить сохранение `bench`, пройти загрузочные
экраны, выполнить действия.

Профилирование GPU: `xctrace record --template 'Metal System Trace' --launch -- <бинарник> ...`
Шим `mtl_d3d11` подписывает энкодеры именами проходов движка (`DEFER_SUN`, `phase_combine`,
`SHADOWED_LIGHTS_RENDER_SUBSPACE`), поэтому в трейсе видно стоимость каждого прохода.

Загрузка GPU в моменте:

```bash
ioreg -r -d 1 -c IOAccelerator -w 0 | grep -o '"Device Utilization %"=[0-9]*'
```

---

## 8. Обновление

```bash
git switch raylink-b73
git pull --ff-only origin raylink-b73
tools/raylink-mac.sh build          # данные и объектники сохраняются
```

Откат на проверенный снимок: `git switch --detach raylink-b73-mac-v1`, затем пересобрать.
Возврат: `git switch raylink-b73`.

Подтягивание апстрима Apple-порта — на отдельной ветке:

```bash
git remote add upstream https://github.com/Reidond/stalker-anomaly-arm64.git
git fetch upstream main
git switch -c update/apple-main raylink-b73
git merge --no-ff --no-commit upstream/main
```

После слияния проверить: лаунчер, меню, повторные загрузки сохранений, переходы окна,
разрешение рендера в обоих пресетах.

---

## 9. Если что-то не так

| симптом | причина и что делать |
|---|---|
| «приложение повреждено» / не запускается | сбитая подпись: `codesign --force --deep --sign - RayLink.app` |
| после переноса каталога падает или не находит данные | CMake-кэш хранит абсолютные пути: удалите `build/macos-arm64-release` и пересоберите |
| перенесли папку с данными | верните её на место `build/raylink/Anomaly` и выполните `tools/raylink-mac.sh package` |
| вылет при quickload | приложите `anomaly-crash.log` и сценарий; в b73 закрыты вылеты инициализации ALife и очистки `CBlendInstance` |
| пустой список сохранений | проверьте, что профиль тот: `~/Library/Application Support/Anomaly/appdata/savedgames` |
| чёрная полоса после выхода из fullscreen | исправлено в b73 (borderless по границам дисплея); если повторится — сообщите размеры окна и дисплея |

---

## 10. Полное удаление

Закройте игру и выполните:

```bash
# код и сборка (18 ГБ)
rm -rf ~/projects/personal/raylink-release

# исходная площадка порта вместе с копией игры (61 ГБ)
rm -rf ~/Projects/raylink-mac

# профиль, сейвы, настройки (52 МБ)
rm -rf ~/Library/Application\ Support/Anomaly
rm -rf ~/Library/Application\ Support/Anomaly\ Workshop
rm -rf ~/Library/Application\ Support/Anomaly\ Workshop.app

# кэши и логи
rm -rf ~/Library/Caches/Anomaly
rm -rf ~/Library/Logs/Anomaly

# ярлыки на рабочем столе
rm -rf ~/Desktop/RayLink\ Co-op.app
rm -rf ~/Desktop/Anomaly\ Workshop.app
```

Если остались скачанные установщики — проверьте `~/Downloads` (`Anomaly*.app`, `Anomaly-*.zip`).

---

## 11. Лицензия

Движок X-Ray — GSC Game World, использование только некоммерческое. Anomaly — Anomaly Team.
Правовые уведомления и лицензии сторонних компонентов — в [`License.txt`](../License.txt)
и рядом с исходниками. При распространении сборок сохраняйте уведомления.
