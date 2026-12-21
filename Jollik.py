"""Build the currently open ESP-IDF project and update only Jollik's app."""
from pathlib import Path
import filecmp
import hashlib
import json
import msvcrt
import os
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
SRC = ROOT / "source"
CACHE = Path(r"D:\workspace\JollyVS")
OUT = CACHE / "out"
IDF = Path(r"D:\.espressif\v5.5.7\esp-idf")
TOOLS = Path(r"C:\Espressif\tools")
VENV = TOOLS / "python/v5.5.7/venv"
PYTHON = VENV / "Scripts/python.exe"
NINJA = TOOLS / "ninja/1.12.1/ninja.exe"
CMAKE = TOOLS / "cmake/3.30.2/bin/cmake.exe"
GCC = TOOLS / "xtensa-esp-elf/esp-14.4.0_20261030/xtensa-esp-elf/bin"
APP = OUT / "speech_commands_recognition.bin"
DEVICE = "44:BD:8D:EC:B8:B8"
FILES = ["CMakeLists.txt", "sdkconfig", "sdkconfig.defaults", "sdkconfig.defaults.esp32s3",
         "partitions.csv", "dependencies.lock"]


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def setup():
    os.environ.update(IDF_TARGET="esp32s3", IDF_PATH=str(IDF), IDF_TOOLS_PATH=str(TOOLS),
                      IDF_PYTHON_ENV_PATH=str(VENV), PYTHONUTF8="1", PYTHONUNBUFFERED="1")
    folders = [PYTHON.parent, CMAKE.parent, NINJA.parent, GCC, TOOLS / "git/bin"]
    os.environ["PATH"] = os.pathsep.join(map(str, folders)) + os.pathsep + os.environ["PATH"]
    for p in (IDF, PYTHON, CMAKE, NINJA, GCC):
        require(p.exists(), f"Не найден компонент ESP-IDF — {p}")


def device():
    from serial.tools.list_ports import comports
    found = [p.device for p in comports() if p.vid == 0x303A and p.pid == 0x1001
             and (p.serial_number or "").upper() == DEVICE]
    require(len(found) == 1, "Джолик не найден. Проверьте USB. Запись не выполнялась.")
    print("Джолик подключён через", found[0], flush=True)
    return found[0]


def run(args):
    with subprocess.Popen([str(x) for x in args], cwd=CACHE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace") as job:
        for line in job.stdout:
            print(line.rstrip().replace(CACHE.as_posix()+"/main/", SRC.as_posix()+"/main/"), flush=True)
        require(job.wait() == 0, f"Ошибка выполнения {Path(args[0]).name}. См. вывод выше.")


def sync():
    require(SRC != CACHE and (SRC / "main/main.c").is_file() and (SRC / "main/servo.c").is_file(),
            "Не найдены исходники проекта.")
    require("CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y" in (SRC / "sdkconfig").read_text(encoding="utf-8"),
            "Для этого Джолика нужна конфигурация 8 МБ.")
    require(hashlib.sha256((SRC / "partitions.csv").read_bytes().replace(b'\r\n',b'\n')).hexdigest()
            == "5796cccc007823b2b85b5f6ad0da590c1ecff90be5c6b53939854cbb78e9c44a", "Разметка изменилась. Автоматическая прошивка остановлена.")
    if not (CACHE / "managed_components").exists():
        deps = Path(r"D:\workspace\Jolly8\managed_components")
        if deps.is_dir():
            shutil.copytree(deps, CACHE / "managed_components")
    rels = [Path(f) for f in FILES]
    for folder in ("main", "components"):
        rels += [p.relative_to(SRC) for p in (SRC / folder).rglob("*") if p.is_file()]
    # Cache only files from this project. A removed source must never stay active.
    index = CACHE / ".jollik-inputs.json"
    previous = json.loads(index.read_text(encoding="utf-8")) if index.exists() else {}
    records = {}
    for rel in rels:
        src, dst = SRC / rel, CACHE / rel
        digest = hashlib.sha256(src.read_bytes()).hexdigest()
        records[rel.as_posix()] = digest
        if not dst.is_file() or not filecmp.cmp(src, dst, shallow=False):
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dst)
            print("Обновлён", rel, flush=True)
    for name in previous.keys() - records.keys():
        p = (CACHE / name).resolve()
        require(any(p.is_relative_to(CACHE / d) for d in ("main", "components")),
                "Неожиданный путь в индексе сборки")
        if p.is_file():
            require(hashlib.sha256(p.read_bytes()).hexdigest() == previous[name],
                    f"В копии сборки изменён файл {p}. Сверьте его с исходниками.")
            p.unlink()
    index.write_text(json.dumps(records, sort_keys=True), encoding="utf-8")
    if not (OUT / "build.ninja").is_file():
        run([CMAKE, "-S", CACHE, "-B", OUT, "-G", "Ninja", "-DPYTHON="+str(PYTHON),
             "-DESP_PLATFORM=1", "-DIDF_TARGET=esp32s3", "-DPYTHON_DEPS_CHECKED=1"])


def validate():
    info = json.loads((OUT / "flasher_args.json").read_text())
    require(info["flash_settings"]["flash_size"] == "8MB" and
            info["flash_files"]["0x10000"] == APP.name, "Неверная конфигурация прошивки.")
    data = APP.read_bytes()
    require(256 < len(data) <= 0x200000 and data[0] == 0xe9 and data[3] >> 4 == 3 and
            data[12:14] == b"\x09\x00" and hashlib.sha256(data[:-32]).digest() == data[-32:],
            "Проверьте размер и формат приложения ESP32-S3.")
    elf = hashlib.sha256(APP.with_suffix(".elf").read_bytes()).digest()
    require(data[176:208] == elf, "Файл приложения не соответствует последней сборке.")
    print(f"Готово: {APP} ({len(data)} байт, ELF {elf.hex()[:9]})", flush=True)


def main(action):
    setup()
    if action == "monitor":
        return subprocess.call([str(PYTHON), "-X", "utf8", str(ROOT / "windows/Jollik.py")])
    CACHE.mkdir(parents=True, exist_ok=True)
    with (CACHE / ".jollik-lock").open("a+b") as lock:
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        if action == "clean":
            if (OUT / "build.ninja").exists():
                run([NINJA, "-C", OUT, "-t", "clean"])
            return 0
        require(action in ("build","check","flash","run"), "Неизвестный режим")
        print("Исходники:", SRC, flush=True)
        sync()
        run([NINJA, "-C", OUT, "-j", "10", "app"])
        validate()
        if action == "build":
            return 0
        port = device()
        args = [PYTHON, "-m", "esptool", "--chip", "esp32s3", "--port", port,
                "--baud", "921600", "write_flash", "0x10000", APP]
        if action == "check":
            print("Проверка без записи:", subprocess.list2cmdline(list(map(str, args))))
            return 0
        print("После перезагрузки Джолик встанет. Освободите лапы.", flush=True)
        if input("Введите 1 и нажмите Enter для записи. Enter без 1 отменяет запуск: ").strip() != "1":
            print("Запись отменена.")
            return 0
        require(device() == port, "Порт изменился. Повторите запуск.")
        run(args)
        print("Прошивка записана. Загрузчик и речевые модели сохранены.")
        return 0


if __name__ == "__main__":
    action = sys.argv[1] if len(sys.argv)>1 else "build"
    try:
        result = main(action)
    except (OSError, RuntimeError, EOFError, ValueError, KeyError) as exc:
        print("Ошибка:", exc, flush=True)
        result = 1
    if action == "run" and sys.stdin.isatty():
        input("Нажмите Enter для выхода.")
    sys.exit(result)
