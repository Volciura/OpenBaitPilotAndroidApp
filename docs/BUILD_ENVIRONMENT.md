# Окружение сборки Android

Установка от 2026-11-05 выполняется локально в `AndroidApp/.toolchain`, без замены
системной Java или Python. Системный Python 3.9.13 используется только для venv
установщика; библиотека приложения — Qt/C++, Python не входит в APK.

Компоненты целевого окружения:

| Компонент | Версия / путь относительно `.toolchain` |
|---|---|
| CMake | 3.31.6, `python/bin/cmake` |
| Ninja | пакет 1.11.1.4, `python/bin/ninja` |
| aqtinstall | 3.3.0, `python/bin/aqt` |
| Gradle | 8.10, wrapper проекта, кэш `.toolchain/gradle` |
| Java | Temurin JDK 17.0.21+9, `jdk17/Contents/Home` |
| Android Command-line Tools | 12.0, `android-sdk/cmdline-tools/12.0` |
| Android SDK Platform | API 35 |
| Android Build Tools | 35.0.0 |
| Android Platform Tools | 37.0.1 |
| Android NDK | 27.3.13750724 (r27d), как в исходниках Kogger |
| Qt host | 6.8.3, `Qt/6.8.3/macos` |
| Qt Android | 6.8.3, `Qt/6.8.3/android_arm64_v8a`, `android_armv7` |

Qt: base, declarative/Quick, SVG, tools/Linguist, translations, Shader Tools,
Qt 5 Compatibility, Positioning, Multimedia; дополнительно SerialPort для host.
Qt Creator и эмулятор не нужны для командной сборки и не устанавливаются.

## Использование

Из каталога AndroidApp:

```sh
source tools/env-android.sh
bash tools/check-android-env.sh
bash tools/build-android.sh
```

`build-android.sh` сам подключает локальное окружение, если `QT_ANDROID_ROOT` не задан.
Для другого каталога инструментов перед source задайте `OBP_TOOLCHAIN_ROOT`.
Python-venv установщика остаётся в исходном `.toolchain/python`; переносить его
как обычный каталог нельзя из-за абсолютных shebang.

Тест backend без полной сборки интерфейса:

```sh
source tools/env-android.sh
cmake -S tests -B build/tests -G Ninja -DCMAKE_PREFIX_PATH="$QT_HOST_PATH"
cmake --build build/tests
ctest --test-dir build/tests --output-on-failure
```

`GRADLE_USER_HOME` и `ANDROID_USER_HOME` тоже находятся внутри `.toolchain`.
Каталоги `.toolchain/` и `build/` исключены из Git. Не добавляйте их в архив исходников.
Точные Python-пакеты записаны в `tools/toolchain-python.lock`.

Логи установки: `.toolchain/sdk-install.log`, `qt-host-install.log`,
`qt-arm64-install.log`, `qt-armv7-install.log`. Фактическое наличие инструментов
проверяет `tools/check-android-env.sh`; таблица выше сама по себе не означает,
что установка завершилась или APK уже собран.

## Источники

- Qt: https://download.qt.io/online/qtsdkrepository/ — host в `mac_x64/desktop`,
  Android 6.8.3 в `all_os/android` (для aqt указывать `all_os`, не `mac`).
- Android SDK: https://dl.google.com/android/repository/repository2-1.xml
- JDK: https://adoptium.net/temurin/releases/?version=17 — проверен SHA-256 архива.
- CMake/Ninja/aqt: PyPI, установка в отдельный venv.
- Сборка Qt Android: https://doc.qt.io/qt-6/android-building-projects-from-commandline.html

Android Command-line Tools 12.0 выбран для работы на JDK 17. Компоненты SDK/NDK
устанавливаются из официального репозитория; стандартные SDK-лицензии приняты
при установке. Не переключайте SDK на другую Java через системные настройки:
используйте `source tools/env-android.sh`.

## Результат проверки 2026-11-05

Установка Qt host, Qt Android ARM64/ARMv7 и Android SDK/NDK завершена успешно.
`check-android-env.sh` прошёл: Java 17, Qt/moc 6.8.3, NDK clang 18.0.4,
CMake и Ninja запускаются. Окружение занимает около 9,6 ГБ до кэшей Gradle/сборки.

Основной Android-проект успешно прошёл CMake configure/generate для arm64-v8a
и armeabi-v7a. Сборочный каталог — `build/android`. Полная сборка APK пока не запускалась.
Host-тест backend собран и выполнен: 1/1 CTest passed (профиль и UDP loopback).
Первый запуск внутри sandbox был остановлен запретом bind локального UDP-сокета;
повторный запуск с разрешённым loopback прошёл успешно.

Старый Xcode на этой машине зависал при автоматическом поиске компилятора. Для
первичной настройки host-тестов использованы дополнительные параметры CMake:

```sh
-DCMAKE_CXX_COMPILER=/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/clang++
-DCMAKE_OSX_SYSROOT=/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk
```

Для Android эта проблема не возникла: используется установленный NDK.

Gradle 8.10 загружен через wrapper и успешно проверен командой `--version` на JDK 17.
Зависимости Maven/Google Android Gradle Plugin будут загружены при первой сборке APK;
для неё пока требуется доступ к интернету.
