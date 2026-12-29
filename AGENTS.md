# MagebloodRoller

Плагин POE2Fixer: автоматический реролл Mageblood с бюджетом, историей продаж и исключениями.

## Сборка

```
cmd //c build.cmd        # из корня проекта, EXIT=0 = успех
```

MSVC (`tools/VC`), C++20, `/utf-8`, ImGui 1.93 из `sdk/POEFixer/imgui`. Артефакт — `MagebloodRoller.dll` в корне.

Поведенческие тесты логики (без UI) — `Tests.cpp`, запуск `tests.cmd` (компилирует `tmp\tests.exe` и гоняет; exit 0 = всё зелено, провалы печатаются построчно):

```
cmd //c tests.cmd
```

Покрытие: матрица «пояс × порог правила × эффект × флаг "без дублей"» на реальных составах (Gold/Silver/Ruby/Topaz), слияние порога точного и составного правила, покрытие групп, вердикты продаж и понижение/удаление правил по продаже, приоритет исключённых Legacy, разбор журнала обоих форматов и эквивалентность миграции v1 → v2.

Второй гейт — `static_assert(selfTest())` в `Roll.h` и `SalesRules.h`: падает на компиляции DLL, если логика вердиктов/покрытия/фиксов сломана. Интерактивный UI в этой среде не запускается (нет POE2Fixer и игры), поведение вкладок проверяется вручную в фиксере после загрузки DLL.

## Релиз

Версия шьётся в `MagebloodRoller.cpp`, строка `POEFIXER_PLUGIN_INFO(...,"X.Y.Z",...)`.

1. Убедиться, что работа в `main` и рабочее дерево чистое.
2. Поднять версию в `POEFIXER_PLUGIN_INFO`, закоммитить **на английском** в конвенции репо: `Release 0.7.5: <что изменилось>`. Отдельный коммит «Bump version to …» тоже допустим.
3. `cmd //c build.cmd`, убедиться что EXIT=0 и что версия попала в бинарник: `rtk grep -c "0\.7\.5" MagebloodRoller.dll`.
4. Собрать архив — **только** через `tools/make-release-zip.ps1`:

   ```
   powershell -NoProfile -ExecutionPolicy Bypass -File tools/make-release-zip.ps1 \
     -Dll "<абсолютный путь>\MagebloodRoller.dll" \
     -OutZip "<абсолютный путь>\tmp\MagebloodRoller.zip"
   ```

   Внутри должна быть одна запись `Plugins/MagebloodRoller/MagebloodRoller.dll`. Проверить: `unzip -l tmp/MagebloodRoller.zip`.

   `tools/` в `.gitignore`, так что в свежем клоне скрипта нет — восстанавливать так:

   ```powershell
   Add-Type -AssemblyName System.IO.Compression
   Add-Type -AssemblyName System.IO.Compression.FileSystem
   $zip=[System.IO.Compression.ZipFile]::Open($OutZip,[System.IO.Compression.ZipArchiveMode]::Create)
   [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,$Dll,
     'Plugins/MagebloodRoller/MagebloodRoller.dll',
     [System.IO.Compression.CompressionLevel]::Optimal)
   $zip.Dispose()
   ```
5. Создать GitHub Release (тег создаёт сам `gh`, лайтвейт, вручную тег ставить не нужно):

   ```
   gh release create v0.7.5 tmp/MagebloodRoller.zip --target main \
     --title "0.7.5" --notes "<описание на английском>"
   ```

   Заголовок — версия **без** `v`, ассет — `MagebloodRoller.zip`, описание на английском (как у прошлых релизов).
6. Запушить ветку и подтянуть тег: `git push origin main`, `git fetch --tags origin`.

### Ловушки, на которые уже наступали

- **`Compress-Archive` запрещён.** На Windows она пишет имена записей с обратным слэшем (`Plugins\MagebloodRoller\...`), апдейтер плагина такую запись отклоняет: `rejected entry ...: backslash in path`, релиз в фиксере падает с Failed. Имена записей задаёт `CreateEntryFromFile` с явным строковым именем — прямой слэш обязателен (требование ZIP-спека).
- **Голого тега недостаточно.** Релиз в этом репо = GitHub Release с ассетом; тег без Release пользователь не видит и скачать не может.
- Перед выкладкой сверять свой архив с прошлым: `unzip -l` у старого релиза показывает эталонный вид имён.
- **Не перезаписывать ассет уже опубликованного тега.** Если апдейтер плагина уже видел релиз и закешировал хеш, замена файла даёт `SHA-256 mismatch` при Retry — состояние у фиксера своё, пересборкой архива это не лечится (случайно с v0.7.5). Правильный ход — новый тег со свежей версией. Перед выкладкой сверять: `gh release view vX --json assets -q '.assets[].digest'` должен совпадать с `sha256sum` локального zip.

## Прочее

- `sdk/`, `tools/`, `tmp/`, `docs/superpowers/` — не версионируются (см. `.gitignore`).
- Журнал правил — `%APPDATA%\MagebloodReroller\journal.tsv`, формат v2 (`MagebloodRoller journal 2`); сериализацию не ломать. Строки: `excluded` (список id через запятую) и `rule<TAB>ids<TAB>through<TAB>exact<TAB>noDup`, где `ids` — id через запятую, `exact`/`noDup` — `0`/`1`. Порядок списка сохраняется, запись всегда в v2.
- Формат v1 (`group`/`combo`) читается один раз: при загрузке плагин делает копию `journal.tsv.v1.bak` и перезаписывает журнал в v2. Если `.bak` уже существует и не пустой — не перезаписывается. Неизвестные строки в v1 пропускаются молча, в v2 — отклоняются с ошибкой загрузки.
- Правило — одна сущность `roller::Rule` (`Roll.h`): `exact=true` — «этот состав целиком» (кнопка «Исключать» в рюкзаке и чекбокс «Ровно этот состав»), `exact=false` — «пояс содержит эти Legacy» (повторы id допустимы), `noDup` осмыслен только при `exact=false`. В журнале, вердиктах продаж и UI различия нет — одно поле `exact`.
- Вкладка «Исключения» показывает один список правил: поиск, фильтр по числу дублей (`roller::matchesDupFilter`), сортировка, «Скрывать покрытыми», массовый порог и «Убрать выбранные» по выделенным `roller::RuleKey`. Любая мутация списка сразу вызывает пересчёт вердиктов — индексы правил в `SaleVerdict` обязаны соответствовать `rules.rules`.
- Счётчик конфликтов продаж ведётся по владельцу конфликта (точное правило приоритетно), поэтому кнопка «зароллит продажи: N» есть у любых правил, а фильтр продаж оставляет только конфликты этого правила. Кнопки-исправления («Роллить только до N%», «Удалить правила состава») действуют только на составные правила — точные правила по продаже не понижаются и не удаляются.