import os
import ctypes
import sys
import re
import time
try:
    import serial
    from serial.tools.list_ports import comports
except ImportError:
    input("Нужен pyserial. Установите его для этой версии Python и нажмите Enter.")
    raise SystemExit(1)

NAMES = ["Молодец", "Сидеть", "Лежать", "Потянись", "Ко мне", "Танцуй",
         "Пока", "Лапу", "Почешись", "Плыви", "Поклон", "Джолик",
         "Покажи, что умеешь", "Джолик, покажи, что умеешь", "Стоп", "Дискотека", "Люблю тебя", "Милый Джоули", "Приветствие"]

def find_board():
    return next((p.device for p in comports() if p.vid == 0x303A and p.pid == 0x1001
                 and (p.serial_number or "").upper() == "44:BD:8D:EC:B8:B8"), None)

def event(line):
    if 'Jolly: ' not in line:
        return
    msg = line.split('Jolly: ', 1)[1]
    if 'Ready |' in msg or msg.startswith("IDLE |"):
        return "Жду обращения по имени"
    if msg.startswith("LISTEN |"):
        return "Слушаю команды"
    if msg.startswith("NAME |"):
        return "Услышал «Джолик»"
    step=re.match(r'SHOW step=(\d+)/(\d+) id=(\d+)',msg)
    if step and int(step[3]) < len(NAMES):
        return f'Шоу · {step[1]} из {step[2]} · {NAMES[int(step[3])]}'
    if msg.startswith("SHOW queued"):
        return "Шоу начнётся после приветствия"
    if msg.startswith("STOP |"):
        return "Отмена шоу или дискотеки после текущего движения"
    if msg.startswith("SHOW cancelled"):
        return "Оставшиеся трюки отменены"
    if msg.startswith("DISCO done | steps="):
        return "Дискотека закончилась. Покачиваний — " + msg.split("=")[-1]
    if msg.startswith("SIT |"):
        return "Сажусь"
    if msg.startswith("RISE |"):
        return "Поднимаюсь"
    if 'fault' in msg or 'Power dip' in msg:
        return "Движения заблокированы"
    m = re.match(r'(START|DONE|SKIP|VOICE) id=(\d+)', msg)
    if m and int(m[2]) < len(NAMES):
        action = {'START':'Выполняю', 'DONE':'Завершил', 'VOICE':'Распознал', 'SKIP':'Пропустил'}[m[1]]
        return f'{action} «{NAMES[int(m[2])]}»'

def connect(seconds=None):
    if os.name == 'nt':
        ctypes.windll.kernel32.SetConsoleTitleW('Джолик · USB')
    print("Джолик  /  журнал команд по USB")
    print("Милый Джоули  •  Cute Jolly  •  Люблю тебя  •  Дискотека")
    print("Только чтение. Для выхода нажмите Ctrl+C. Перед прошивкой закройте окно.")
    while True:
        name = find_board()
        if not name:
            print("Подключите Джолика по USB.")
            if seconds: return
            time.sleep(3)
            continue
        p = serial.Serial(baudrate=115200,timeout=0.25)
        p.port = name
        p.rts = p.dtr = False
        try:
            with p:
                title = f'Джолик ({name})'
                if os.name == 'nt':
                    ctypes.windll.kernel32.SetConsoleTitleW(title)
                print(f"\n{title}  ·  подключён")
                print("Hi, Jolly / Джолик    →    команда    →    Bye, Jolly / Пока")
                print("Лапу  •  Почешись  •  Плыви  •  Поклон  •  Сидеть  •  Лежать")
                print("Танцуй  •  Ко мне  •  Потянись  •  Молодец\n")
                print("Покажи, что умеешь  •  Show time  •  Стоп")
                started=last=time.monotonic()
                heard=False
                pending=b''
                while seconds is None or time.monotonic()-started < seconds:
                    data=p.read(2048)
                    if data:
                        pending+=data
                        last=time.monotonic()
                        while b'\n' in pending:
                            line,pending=pending.split(b'\n',1)
                            line=line.decode('utf-8','replace').strip()
                            if "Jolly: " in line and not heard:
                                heard=True
                                print(time.strftime('%H:%M:%S'),"  Плата отвечает")
                            text=event(line)
                            if text: print(time.strftime('%H:%M:%S')," ",text,flush=True)
                        if len(pending)>8192: pending=b''
                    if time.monotonic()-last>15:
                        print("Нет данных более 15 секунд. Проверьте подключение.")
                        last=time.monotonic()
                        heard=False
                return
        except (serial.SerialException, OSError):
            print("Порт отключён или занят. Закройте другие мониторы порта.")
            if seconds: return
            time.sleep(3)

if __name__ == '__main__':
    try: connect()
    except KeyboardInterrupt: pass
