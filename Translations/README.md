# Translations

Сюда кладутся переводы, которые Tolmach забирает с GitHub.

У каждого мода своя папка. Имя папки может быть любым: плагин ищет перевод по Nexus ID, а не по названию папки.

В папке обязателен файл `mod.json`:

```json
{"nexusId": 12345}
```

Рядом лежат файлы перевода: JSON Tolmach, XML xTranslator или SST.

Пример:

```
Translations/
  Alternate Start/
    mod.json
    alternate start - live another life_english_russian.sst
```
