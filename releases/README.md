# Amnezia sync — Builds (Android & Windows)

В этой ветке (`amnezia-sync`) собраны исходный код и готовые сборки **Amnezia sync** с синхронизацией через свой VDS (SSH), REST Sync Server и Google Drive, а также переключением VPN по добавленным VDS-серверам.

## Готовые сборки в `releases/`
- **Android (arm64-v8a, подписанный APK):** `releases/AmneziaSync-arm64-v8a-signed.apk`
- **Windows (x64, портативный архив):** `releases/AmneziaSync-windows-x64.zip`
  - Распакуйте архив и запустите `AmneziaVPN.exe` (для работы VPN-туннелей запускайте от имени администратора или установите сервис `AmneziaVPN-service.exe -i`).
- **Дополнительный REST-сервер синхронизации:** `releases/mock_sync_server.py` (опционально для вкладки `Sync Server`).

## Основные доработки по сравнению с upstream
- Переименование приложения и сервисов в **Amnezia sync**.
- Экран **Account & Sync** (`PageSettingsAccount.qml`) доступен сразу со стартового экрана и из настроек.
- Синхронизация и автоподключение через **собственный VDS (SSH)** (`$HOME/.amnezia/sync.json`) с поддержкой нескольких VDS-серверов, слиянием списка серверов и переключателем VPN на каждом добавленном сервере.
- Индикатор онлайн/офлайн статуса серверов в списке серверов на главном экране (зелёный — сервер онлайн, красный — недоступен).
- Режим раздельного туннелирования **«Через VPN»** (только выбранные приложения работают через VPN) по умолчанию и с поддержкой как Android, так и Windows.
- Автоматический перенос прошлых настроек от `AmneziaVPN` на Windows при первом запуске (`Migrations::migrateWindowsSettings`).
- Автоматическая проверка и установка/загрузка обновлений напрямую из GitHub Releases репозитория `amdallz/amnezia-sync`.
- Поддержка сборки под **Windows (Qt 6.10.3 MinGW x64 + Conan)** и **Android (arm64-v8a)**.
