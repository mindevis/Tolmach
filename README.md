# Tolmach

SKSE-плагин для Skyrim SE 1.7.104. Переводы хранятся на диске и применяются в уже запущенной игре.

## Зависимости в игре

- Skyrim Special Edition 1.7.104
- SKSE64 2.3.1
- Address Library for SKSE Plugins v13
- SKSE Menu Framework 3.24
- Prisma UI, необязательно: если установлен, окно Tolmach открывается в нём
- Magelight UI, необязательно: используется, если Prisma UI нет

## Установка

Установите архив `dist/Tolmach-0.1.0.zip` через FOMOD. Установщик проверяет, что в `Data\SKSE\Plugins` есть `versionlib-1-7-104-0.bin` и `SKSEMenuFramework.dll`. Если какого-то из этих файлов нет, установка Tolmach не продолжается. `PrismaUI.dll` и `Magelight.dll` проверяются отдельно и установку не блокируют. SKSE64 ставится в корень игры, поэтому FOMOD проверяет плагины внутри Data. Переводы в архив не входят. После запуска игры Tolmach создаёт папку `SKSE/Plugins/Tolmach/mods/<имя мода>` для каждого мода с плагином ESP, ESM или ESL. В папку мода кладутся его переводы: JSON, XML или SST. Если переводов несколько, в окне Tolmach выбирается, какой подключить. Для одного плагина подключённым остаётся один перевод.

Переводы из репозитория лежат в `Translations/<любое имя папки>/`. Отдельный `mod.json` не нужен: Nexus ID пишется в начале имени файла, например `272_перевод.sst`. Tolmach скачивает эти папки с `https://github.com/mindevis/Tolmach` и показывает перевод у мода с тем же Nexus ID. Название папки для сопоставления не используется.

Поддержка DSD необязательна. Если Dynamic String Distributor не загружен, Tolmach читает JSON из `SKSE/Plugins/DynamicStringDistributor` и применяет их сам. Если DSD загружен, эти файлы применяет DSD.

Переводы xTranslator кладутся в папку мода: XML `SSTXMLRessources` и словарь `.sst`. Старые папки `SKSE/Plugins/Tolmach/packages` и `SKSE/Plugins/Tolmach/xtranslator` тоже читаются. Tolmach применяет перевод сам, исходный плагин не заменяется.

Эта сборка применяет поля FULL, NAM1, NNAM, ITXT, DESC, CNAM и RNAM. Для SST владелец формы берётся из списка мастер-файлов. Голосовые файлы не входят.

Каталог локализаций читает публичный JSON по адресу `catalogUrl` из `SKSE/Plugins/Tolmach/settings.txt`. Токен не нужен. Если адрес пустой, читается `SKSE/Plugins/Tolmach/catalog.json`. Скачанный файл принимается только когда его SHA-256 совпадает с каталогом. Сверка подтверждает совпадение файла, а не доверие к автору. После загрузки перевод остаётся выключенным, пока не нажата кнопка «Подключить». Последняя удачная копия каталога хранится в `SKSE/Plugins/Tolmach/cache`.

Найденный перевод остаётся выключенным, пока в окне Tolmach не нажата кнопка «Подключить». Повторный запуск игры сохраняет только те переводы, которые пользователь подключил сам.

Если установлен Prisma UI, окно Tolmach открывается в нём. Если Prisma UI нет, а Magelight UI установлен, окно открывается в Magelight. Если нет ни Prisma UI, ни Magelight UI, моды, установленные переводы, каталог локализаций и подключение открываются в разделах Tolmach внутри SKSE Menu Framework. Prisma UI и Magelight UI одновременно не используются.

Шрифт меню по умолчанию, Futura Condensed (EN), не содержит кириллицы, и вместо русских букв рисуются знаки вопроса. `ATolmach.dll` загружается раньше SKSE Menu Framework и ставит в `SKSE/Plugins/SKSEMenuFramework.ini` шрифт `Futura Condensed (RU)` и `EnableCyrillic = true`, если там ещё стоит английский шрифт по умолчанию. Оба файла из архива должны лежать в `SKSE/Plugins`, рядом с `ATolmach_preload.txt`.

## Сборка

Нужны Visual Studio 2022, CMake и vcpkg.

```powershell
$env:VCPKG_ROOT = "C:\Users\minde\Tolmach\extern\vcpkg"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
```
