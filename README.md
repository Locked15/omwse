# OMWSE

OpenMW Script Extender — экспериментальный интерфейс для модов OpenMW. Rust обменивается сообщениями с Lua через игровой журнал и VFS. Исходный исполняемый файл OpenMW остаётся без изменений.

В комплекте Windows запусти OMWSE.exe для настройки игры через штатный Launcher. Описание установки см. в [Проверка OMWSE](docs/operations/verification.md).

Собери хост через `cargo build --locked`. Первый потребитель — [Harness OpenMW Connector](https://github.com/Locked15/harness-openmw-connector/tree/develop). Запуск и границы поддержки описаны в [Документация OMWSE](docs/README.md).

Лицензия GPL-3.0-only. Проект независимый. Загрузка существующих модов MWSE-Lua пока не поддерживается.
