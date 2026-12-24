"""Material SD — Python 3 + pyserial. Run directly or package via PyInstaller."""
import os
import queue
import tempfile
import threading
import zlib
from pathlib import Path, PurePosixPath
import tkinter as tk
from tkinter import ttk, filedialog, messagebox
import serial
from serial.tools import list_ports


class Card:
    def __init__(self, port, progress):
        self.progress = progress
        self.io = serial.Serial(baudrate=115200, timeout=6, write_timeout=6)
        self.io.dtr = self.io.rts = False
        self.io.port = port
        self.io.open()

    def command(self, op, path):
        data = str(path).encode("utf-8")
        if not data.startswith(b"/") or len(data) > 240 or any(c < 32 for c in data):
            raise ValueError("Недопустимый путь или более 240 байт в имени с путём")
        self.io.reset_input_buffer()
        self.io.write(b"\nM1 " + op.encode("ascii") + b" " + data + b"\n")

    def reply(self):
        raw = self.io.read_until(b"\n", 1100)
        if not raw.startswith(b"M1 ") or not raw.endswith(b"\n"):
            raise OSError("Нет ответа. Проверь порт и открой USB на экране лаунчера")
        msg = raw[3:].rstrip(b"\r\n").decode("utf-8")
        errors = {"EXISTS": "Такой файл уже есть. Переименуй файл на ПК",
                  "TEMP": "Имя временного файла занято. Повтори загрузку",
                  "ERROR": "Ошибка SD или передачи. Проверь место на карте и путь"}
        if msg in errors:
            raise OSError(errors[msg])
        return msg

    def expect(self, value):
        if self.reply() != value:
            raise OSError("Данные не совпали. Повтори передачу")

    def ls(self, folder):
        self.command("LIST", folder)
        items = []
        while True:
            msg = self.reply()
            if msg == "END":
                return sorted(items, key=lambda x: (x[0], x[2].casefold()))
            kind, size, name = msg.split(" ", 2)
            if kind not in ("D", "F") or name in (".", "..") or "/" in name or "\\" in name:
                raise ValueError("Недопустимое имя файла на карте")
            items.append((kind, int(size), name))

    def put(self, source, folder):
        with source.open("rb") as f:
            size = os.fstat(f.fileno()).st_size
            if size > 0xffffffff:
                raise ValueError("Файл слишком большой для FAT32")
            crc = 0
            while chunk := f.read(65536):
                crc = zlib.crc32(chunk, crc)
            f.seek(0)
            self.command(f"PUT {size} {crc}", folder / source.name)
            self.expect(f"READY {size}")
            for pos in range(0, size, 1024):
                data = f.read(min(1024, size - pos))
                if len(data) != min(1024, size - pos) or self.io.write(data) != len(data):
                    raise OSError("Запись прервана")
                if pos + len(data) < size:
                    self.expect("NEXT")
                self.progress(pos + len(data), size)
            self.expect(f"OK {crc}")

    def get(self, path, dest):
        self.command("GET", path)
        msg = self.reply()
        if not msg.startswith("READY "):
            raise OSError("Не удалось открыть файл на карте")
        size = int(msg[6:])
        crc = 0
        tmp = tempfile.NamedTemporaryFile(dir=dest.parent, delete=False)
        try:
            with tmp:
                for pos in range(0, size, 1024):
                    n = min(1024, size - pos)
                    data = self.io.read(n)
                    if len(data) != n:
                        raise OSError("Передача прервана")
                    tmp.write(data)
                    crc = zlib.crc32(data, crc)
                    self.progress(pos + n, size)
            self.expect(f"OK {crc}")
            os.replace(tmp.name, dest)
        finally:
            Path(tmp.name).unlink(missing_ok=True)

    def flash(self, path):
        self.command("FLASH", path)
        self.expect("CONFIRM")


def main():
    root = tk.Tk()
    root.title("Material SD   /   MateralLauncherDev v2")
    root.geometry("720x490")
    root.minsize(630, 400)
    root.option_add("*Font", "{Segoe UI} 10")
    pane = ttk.Frame(root, padding=16)
    pane.pack(expand=True, fill="both")
    top = ttk.Frame(pane)
    top.pack(fill="x")
    ttk.Label(top, text="SD по USB", font=("Segoe UI", 17, "bold")).pack(side="left")
    port = ttk.Combobox(top, state="readonly", width=12)
    events = queue.Queue()
    card = None
    busy = False
    folder = PurePosixPath("/")
    location = tk.StringVar(value="/")
    status = tk.StringVar(value="Выбери USB на плате, затем порт и нажми «Открыть SD»")
    buttons = []

    def button(parent, title, action, side="left"):
        b = ttk.Button(parent, text=title, command=action)
        b.pack(side=side, padx=3)
        buttons.append(b)

    def ports():
        devices = sorted(list_ports.comports(), key=lambda p: p.vid is None)
        port["values"] = [p.device for p in devices]
        port.set(devices[0].device if devices else "")

    def progress(done, total):
        events.put(("progress", (done, total)))

    def run(op, arg=None):
        nonlocal busy
        if busy:
            return
        selected = port.get()
        if (op != "ls" or arg != PurePosixPath("/")) and (not card or card.io.port != selected):
            return status.set("Сначала нажми «Открыть SD» для выбранного порта")
        if not selected:
            return status.set("Подключи плату и обнови порты")
        busy = True
        for b in buttons:
            b.state(["disabled"])
        port.state(["disabled"])
        bar["value"] = 0
        status.set("Обмен с SD-картой…")

        def worker():
            nonlocal card
            try:
                if card and card.io.port != selected:
                    card.io.close()
                    card = None
                if not card:
                    card = Card(selected, progress)
                if op == "flash":
                    card.flash(arg)
                    card.io.close()
                    card = None
                    events.put(("done", "Подтверди прошивку на плате. Дождись перезагрузки"))
                    return
                if op == "get":
                    card.get(*arg)
                if op == "put":
                    card.put(arg, folder)
                target = arg if op == "ls" else folder
                if op != "get":
                    events.put(("files", (target, card.ls(target))))
                events.put(("done", "Карта открыта" if op == "ls" else "Передано. CRC32 совпадает"))
            except Exception as exc:
                if card:
                    card.io.close()
                    card = None
                events.put(("error", str(exc)))
        threading.Thread(target=worker, daemon=True).start()

    def poll():
        nonlocal busy, folder
        while not events.empty():
            kind, value = events.get()
            if kind == "progress":
                done, total = value
                bar["value"] = done * 100 / total
                status.set(f"{done:,} из {total:,} байт")
            elif kind == "files":
                folder, items = value
                location.set(str(folder))
                tree.delete(*tree.get_children())
                for typ, size, name in items:
                    tree.insert("", "end", text=name, values=("Папка" if typ == "D" else f"{size:,} Б"), tags=(typ,))
            else:
                status.set(value)
                bar["value"] = 100 if kind == "done" else 0
                busy = False
                port.state(["!disabled"])
                for b in buttons:
                    b.state(["!disabled"])
                if kind == "error":
                    messagebox.showerror("Material SD", value)
        root.after(60, poll)

    def action(op):
        if busy or not tree.selection():
            return
        item = tree.item(tree.selection()[0])
        path = folder / str(item["text"])
        if "D" in item["tags"]:
            return run("ls", path)
        if op == "flash":
            if path.suffix.lower() != ".bin":
                return status.set("Выбери прошивку .bin для ESP32")
            if messagebox.askyesno("Прошивка", f"Отправить запрос на установку {path}?"):
                run("flash", path)
        else:
            dest = filedialog.asksaveasfilename(initialfile=path.name, confirmoverwrite=True)
            if dest:
                run("get", (path, Path(dest)))

    def upload():
        name = filedialog.askopenfilename()
        if name:
            run("put", Path(name))

    def close():
        if busy:
            return status.set("Дождись завершения передачи")
        if card:
            card.io.close()
        root.destroy()

    button(top, "Открыть SD", lambda: run("ls", PurePosixPath("/")), "right")
    button(top, "Обновить порты", ports, "right")
    port.pack(side="right", padx=5)
    ports()
    ttk.Label(pane, textvariable=location).pack(anchor="w", pady=8)
    tree = ttk.Treeview(pane, columns=("size",), selectmode="browse")
    tree.heading("#0", text="Имя", anchor="w")
    tree.heading("size", text="Размер", anchor="e")
    tree.column("size", width=135, anchor="e", stretch=False)
    scroll = ttk.Scrollbar(pane, command=tree.yview)
    tree.configure(yscrollcommand=scroll.set)
    bottom = ttk.Frame(pane)
    bottom.pack(side="bottom", fill="x")
    toolbar = ttk.Frame(bottom)
    toolbar.pack(fill="x", pady=10)
    button(toolbar, "Вверх", lambda: run("ls", folder.parent))
    button(toolbar, "Обновить", lambda: run("ls", folder))
    button(toolbar, "На SD…", upload)
    button(toolbar, "Скачать…", lambda: action("get"))
    button(toolbar, "Прошить .bin", lambda: action("flash"), "right")
    bar = ttk.Progressbar(bottom)
    bar.pack(fill="x")
    ttk.Label(bottom, textvariable=status).pack(anchor="w", pady=4)
    scroll.pack(side="right", fill="y")
    tree.pack(expand=True, fill="both")
    tree.bind("<Double-1>", lambda e: action("get") if tree.identify_row(e.y) else None)
    root.protocol("WM_DELETE_WINDOW", close)
    poll()
    root.mainloop()


if __name__ == "__main__":
    main()
