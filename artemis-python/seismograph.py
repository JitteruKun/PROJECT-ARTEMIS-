import tkinter as tk
from tkinter import ttk, messagebox
import serial
import serial.tools.list_ports
import threading
import queue
import collections
import time

class SeismometerApp:
    def __init__(self, root):
        self.root = root
        self.root.title("ARTEMIS Natural Disaster Safe - Seismometer")
        self.root.geometry("1000x750")
        self.root.configure(bg="#121212")

        # Color Palette
        self.bg_color = "#121212"
        self.card_color = "#1e1e1e"
        self.text_color = "#ffffff"
        self.accent_color = "#00adb5"
        self.color_x = "#00f0ff" # Neon Cyan
        self.color_y = "#39ff14" # Neon Green
        self.color_z = "#ff007f" # Neon Pink
        self.color_vib = "#ffea00" # Neon Yellow

        # Queues & Threads
        self.data_queue = queue.Queue()
        self.serial_port = None
        self.is_connected = False
        self.read_thread = None

        # Data Buffers (rolling window of last 300 samples)
        self.max_samples = 300
        self.history_x = collections.deque([0.0] * self.max_samples, maxlen=self.max_samples)
        self.history_y = collections.deque([0.0] * self.max_samples, maxlen=self.max_samples)
        self.history_z = collections.deque([1.0] * self.max_samples, maxlen=self.max_samples) # Gravity starts at ~1G on Z
        self.history_vib = collections.deque([0] * self.max_samples, maxlen=self.max_samples)
        self.history_water = collections.deque([0] * self.max_samples, maxlen=self.max_samples)

        self.setup_ui()
        self.scan_ports()
        
        # Start GUI periodic update loop
        self.update_gui()

    def setup_ui(self):
        style = ttk.Style()
        style.theme_use('clam')
        style.configure('TCombobox', fieldbackground=self.card_color, background=self.accent_color, foreground=self.text_color)
        
        # --- Top Control Bar ---
        top_bar = tk.Frame(self.root, bg=self.card_color, height=60)
        top_bar.pack(fill=tk.X, side=tk.TOP, padx=10, pady=5)

        title_lbl = tk.Label(top_bar, text="ARTEMIS SEISMOMETER MONITOR", font=("Consolas", 15, "bold"), bg=self.card_color, fg=self.accent_color)
        title_lbl.pack(side=tk.LEFT, padx=15, pady=10)

        # Port Select Dropdown
        port_label = tk.Label(top_bar, text="Serial Port:", font=("Consolas", 10), bg=self.card_color, fg=self.text_color)
        port_label.pack(side=tk.LEFT, padx=(15, 5))

        self.port_var = tk.StringVar()
        self.port_combo = ttk.Combobox(top_bar, textvariable=self.port_var, width=12, state="readonly")
        self.port_combo.pack(side=tk.LEFT, padx=5)

        # Connect / Disconnect Buttons
        self.btn_connect = tk.Button(top_bar, text="Connect", font=("Consolas", 10, "bold"), bg="#0984e3", fg="white", activebackground="#74b9ff", borderwidth=0, padx=10, pady=2, command=self.toggle_connection)
        self.btn_connect.pack(side=tk.LEFT, padx=10)

        btn_refresh = tk.Button(top_bar, text="Refresh", font=("Consolas", 10), bg="#2d3436", fg="white", activebackground="#636e72", borderwidth=0, padx=10, pady=2, command=self.scan_ports)
        btn_refresh.pack(side=tk.LEFT, padx=5)

        # --- Live Metrics Panels ---
        metrics_frame = tk.Frame(self.root, bg=self.bg_color)
        metrics_frame.pack(fill=tk.X, padx=10, pady=5)

        # Metric Box Constructor Helper
        def create_metric_card(parent, title, value_var_name, border_color):
            card = tk.Frame(parent, bg=self.card_color, highlightbackground=border_color, highlightthickness=1)
            card.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=5)
            
            lbl_title = tk.Label(card, text=title, font=("Consolas", 9, "bold"), bg=self.card_color, fg=border_color)
            lbl_title.pack(anchor=tk.W, padx=10, pady=(5, 0))
            
            lbl_val = tk.Label(card, text="0.00 G", font=("Consolas", 16, "bold"), bg=self.card_color, fg=self.text_color)
            lbl_val.pack(anchor=tk.W, padx=10, pady=(0, 5))
            setattr(self, value_var_name, lbl_val)

        create_metric_card(metrics_frame, "X-AXIS FORCE", "val_x", self.color_x)
        create_metric_card(metrics_frame, "Y-AXIS FORCE", "val_y", self.color_y)
        create_metric_card(metrics_frame, "Z-AXIS FORCE", "val_z", self.color_z)

        # Vibration Alert Card
        self.card_vib = tk.Frame(metrics_frame, bg=self.card_color, highlightbackground="#2d3436", highlightthickness=1)
        self.card_vib.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=5)
        lbl_vib_title = tk.Label(self.card_vib, text="VIBRATION SENSOR", font=("Consolas", 9, "bold"), bg=self.card_color, fg=self.color_vib)
        lbl_vib_title.pack(anchor=tk.W, padx=10, pady=(5, 0))
        self.lbl_vib_status = tk.Label(self.card_vib, text="STABLE", font=("Consolas", 16, "bold"), bg=self.card_color, fg="#2ecc71")
        self.lbl_vib_status.pack(anchor=tk.W, padx=10, pady=(0, 5))

        # Water Alert Card
        self.card_water = tk.Frame(metrics_frame, bg=self.card_color, highlightbackground="#2d3436", highlightthickness=1)
        self.card_water.pack(side=tk.LEFT, fill=tk.BOTH, expand=True, padx=5)
        lbl_water_title = tk.Label(self.card_water, text="WATER LEVEL", font=("Consolas", 9, "bold"), bg=self.card_color, fg=self.accent_color)
        lbl_water_title.pack(anchor=tk.W, padx=10, pady=(5, 0))
        self.lbl_water_status = tk.Label(self.card_water, text="DRY", font=("Consolas", 16, "bold"), bg=self.card_color, fg="#2ecc71")
        self.lbl_water_status.pack(anchor=tk.W, padx=10, pady=(0, 5))

        # --- Main Viewport (Split horizontally: Graph on Top, Console on Bottom) ---
        main_pane = tk.Frame(self.root, bg=self.bg_color)
        main_pane.pack(fill=tk.BOTH, expand=True, padx=10, pady=5)

        # Graph Container
        canvas_container = tk.Frame(main_pane, bg=self.card_color)
        canvas_container.pack(fill=tk.BOTH, expand=True, side=tk.TOP, pady=(0, 5))

        tk.Label(canvas_container, text="LIVE WAVEFORM VISUALIZATION (+/- 4.0G Range)", font=("Consolas", 9, "bold"), bg=self.card_color, fg=self.accent_color).pack(anchor=tk.W, padx=10, pady=(5, 2))

        self.canvas = tk.Canvas(canvas_container, bg="#181818", highlightthickness=0, height=280)
        self.canvas.pack(fill=tk.BOTH, expand=True, padx=10, pady=(0, 10))
        self.canvas.bind("<Configure>", self.on_canvas_resize)

        # Console Logs Container
        console_container = tk.Frame(main_pane, bg=self.card_color, height=180)
        console_container.pack_propagate(False)
        console_container.pack(fill=tk.BOTH, expand=False, side=tk.BOTTOM, pady=(5, 0))

        tk.Label(console_container, text="ESP32 SERIAL SYSTEM LOGS & STARTUP DIAGNOSTICS", font=("Consolas", 9, "bold"), bg=self.card_color, fg="#bdc3c7").pack(anchor=tk.W, padx=10, pady=(5, 2))

        self.log_text = tk.Text(console_container, bg="#121212", fg="#00f0ff", insertbackground="white", font=("Consolas", 9), borderwidth=0, highlightthickness=0)
        scrollbar = ttk.Scrollbar(console_container, command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=scrollbar.set)
        
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y, padx=(0, 10), pady=(0, 10))
        self.log_text.pack(fill=tk.BOTH, expand=True, padx=(10, 0), pady=(0, 10))

        # --- Status Bar ---
        self.status_bar = tk.Label(self.root, text="Disconnected. Select a port and click Connect.", font=("Consolas", 9), bg=self.card_color, fg="#bdc3c7", anchor=tk.W, padx=15, pady=5)
        self.status_bar.pack(fill=tk.X, side=tk.BOTTOM, padx=10, pady=5)

    def scan_ports(self):
        ports = serial.tools.list_ports.comports()
        port_list = [p.device for p in ports]
        self.port_combo['values'] = port_list
        if port_list:
            self.port_combo.current(0)
            self.status_bar.config(text=f"Found {len(port_list)} port(s). Select your ESP32's COM port.")
        else:
            self.port_var.set("")
            self.status_bar.config(text="No active Serial Ports detected. Plug in your ESP32 and click 'Refresh'.")

    def toggle_connection(self):
        if not self.is_connected:
            port = self.port_var.get()
            if not port:
                messagebox.showerror("Error", "Please select a valid COM port!")
                return
            try:
                self.serial_port = serial.Serial(port, 115200, timeout=1)
                # Ensure ESP32 is released from boot reset (DTR/RTS auto-reset circuit)
                self.serial_port.dtr = False
                self.serial_port.rts = False
                time.sleep(0.1)
                self.serial_port.dtr = True
                self.serial_port.rts = True
                self.is_connected = True
                self.btn_connect.config(text="Disconnect", bg="#d63031")
                self.status_bar.config(text=f"Connected successfully to {port} @ 115200 baud.", fg="#2ecc71")
                self.log_text.insert(tk.END, f"[MONITOR] Opening serial connection to {port}...\n")
                
                # Start background listening thread
                self.read_thread = threading.Thread(target=self.read_serial_loop, daemon=True)
                self.read_thread.start()
            except Exception as e:
                messagebox.showerror("Connection Failed", f"Could not connect to {port}:\n{str(e)}")
        else:
            self.is_connected = False
            if self.serial_port and self.serial_port.is_open:
                self.serial_port.close()
            self.btn_connect.config(text="Connect", bg="#0984e3")
            self.status_bar.config(text="Disconnected.", fg="#bdc3c7")
            self.lbl_vib_status.config(text="STABLE", fg="#2ecc71")
            self.card_vib.config(highlightbackground="#2d3436")
            self.log_text.insert(tk.END, "[MONITOR] Serial connection closed.\n")
            self.log_text.see(tk.END)

    def read_serial_loop(self):
        while self.is_connected:
            try:
                if self.serial_port and self.serial_port.in_waiting:
                    line = self.serial_port.readline().decode('utf-8', errors='ignore').strip()
                    if line.startswith("SEIS:"):
                        parts = line[5:].split(',')
                        if len(parts) >= 4:
                            x = float(parts[0])
                            y = float(parts[1])
                            z = float(parts[2])
                            vib = int(parts[3])
                            water = int(parts[4]) if len(parts) > 4 else 0
                            self.data_queue.put(("DATA", (x, y, z, vib, water)))
                    else:
                        if line:
                            self.data_queue.put(("LOG", line))
            except Exception as e:
                print(f"Serial Error: {e}")
                self.is_connected = False
                self.data_queue.put(("DISCONNECTED", None))
                break
            time.sleep(0.002)

    def on_canvas_resize(self, event):
        self.redraw_graph()

    def update_gui(self):
        new_data = False
        while not self.data_queue.empty():
            msg_type, payload = self.data_queue.get()
            
            if msg_type == "DISCONNECTED":
                self.is_connected = False
                self.btn_connect.config(text="Connect", bg="#0984e3")
                self.status_bar.config(text="Connection lost! Board disconnected.", fg="#e74c3c")
                self.log_text.insert(tk.END, "[MONITOR] ERROR: Serial interface disconnected unexpectedly.\n")
                self.log_text.see(tk.END)
                continue
                
            elif msg_type == "LOG":
                # Print non-telemetry logs in the console panel
                self.log_text.insert(tk.END, payload + "\n")
                self.log_text.see(tk.END)
                
            elif msg_type == "DATA":
                x, y, z, vib, water = payload
                self.history_x.append(x)
                self.history_y.append(y)
                self.history_z.append(z)
                self.history_vib.append(vib)
                self.history_water.append(water)
                new_data = True

                # Update live value badges
                self.val_x.config(text=f"{x:+.2f} G")
                self.val_y.config(text=f"{y:+.2f} G")
                self.val_z.config(text=f"{z:+.2f} G")

                if vib == 1:
                    self.lbl_vib_status.config(text="TRIGGERED", fg="#e74c3c")
                    self.card_vib.config(highlightbackground="#e74c3c")
                else:
                    self.lbl_vib_status.config(text="STABLE", fg="#2ecc71")
                    self.card_vib.config(highlightbackground="#2d3436")

                if water == 1:
                    self.lbl_water_status.config(text="FLOOD!", fg="#e74c3c")
                    self.card_water.config(highlightbackground="#e74c3c")
                else:
                    self.lbl_water_status.config(text="DRY", fg="#2ecc71")
                    self.card_water.config(highlightbackground="#2d3436")

        if new_data:
            self.redraw_graph()

        # Update loop @ ~60Hz
        self.root.after(16, self.update_gui)

    def redraw_graph(self):
        w = self.canvas.winfo_width()
        h = self.canvas.winfo_height()
        if w < 10 or h < 10:
            return

        self.canvas.delete("all")

        mid_y = h / 2
        # +/- 4G total scale
        g_scale = h / 8.0

        # Draw grid baselines
        self.canvas.create_line(0, mid_y, w, mid_y, fill="#2c3e50", dash=(4, 4))
        self.canvas.create_text(25, mid_y - 10, text="0.0 G", fill="#7f8c8d", font=("Consolas", 8))

        self.canvas.create_line(0, mid_y - g_scale, w, mid_y - g_scale, fill="#2c3e50", dash=(2, 8))
        self.canvas.create_text(25, mid_y - g_scale - 10, text="+1.0 G", fill="#7f8c8d", font=("Consolas", 8))

        self.canvas.create_line(0, mid_y + g_scale, w, mid_y + g_scale, fill="#2c3e50", dash=(2, 8))
        self.canvas.create_text(25, mid_y + g_scale - 10, text="-1.0 G", fill="#7f8c8d", font=("Consolas", 8))

        # Space out our 300 data points across the Canvas width
        step_x = w / (self.max_samples - 1)

        points_x = []
        points_y = []
        points_z = []

        for i in range(len(self.history_x)):
            px = i * step_x
            py_x = mid_y - (self.history_x[i] * g_scale)
            py_y = mid_y - (self.history_y[i] * g_scale)
            py_z = mid_y - (self.history_z[i] * g_scale)

            points_x.append((px, py_x))
            points_y.append((px, py_y))
            points_z.append((px, py_z))

        # Render the lines
        self.draw_trace(points_x, self.color_x, "X_axis")
        self.draw_trace(points_y, self.color_y, "Y_axis")
        self.draw_trace(points_z, self.color_z, "Z_axis")

        # Overlay Color Legend Box
        self.canvas.create_rectangle(w - 150, 10, w - 10, 80, fill="#121212", outline="#2d3436")
        self.canvas.create_line(w - 140, 25, w - 110, 25, fill=self.color_x, width=2)
        self.canvas.create_text(w - 100, 25, text="X Axis (g)", fill=self.text_color, font=("Consolas", 8), anchor=tk.W)
        self.canvas.create_line(w - 140, 45, w - 110, 45, fill=self.color_y, width=2)
        self.canvas.create_text(w - 100, 45, text="Y Axis (g)", fill=self.text_color, font=("Consolas", 8), anchor=tk.W)
        self.canvas.create_line(w - 140, 65, w - 110, 65, fill=self.color_z, width=2)
        self.canvas.create_text(w - 100, 65, text="Z Axis (g)", fill=self.text_color, font=("Consolas", 8), anchor=tk.W)

    def draw_trace(self, points, color, tag):
        if len(points) < 2:
            return
        flat_points = [coord for pt in points for coord in pt]
        self.canvas.create_line(flat_points, fill=color, width=2, tags=tag)

if __name__ == "__main__":
    root = tk.Tk()
    app = SeismometerApp(root)
    root.mainloop()