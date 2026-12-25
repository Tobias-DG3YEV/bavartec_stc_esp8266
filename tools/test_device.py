#!/usr/bin/env python3
"""End-to-end tests: the real sketch, running in the core's host emulator, against
the independent reference client.

  test_device.py EMULATOR_BINARY        (tools/run_tests.sh does this)

Not covered by an emulator: the radio, flash wear, timing and memory of the chip.
"""
import concurrent.futures, contextlib, itertools, os, pathlib, pty, socket, struct, subprocess, sys, tempfile, threading, time, unittest, urllib.parse

from stc_client import Client, ProtocolError, form, open_response, seal_request

BINARY = os.path.abspath(sys.argv.pop(1)) if len(sys.argv) > 1 else None


SPEED = 4  # of the device's clock


def sleep(seconds):
    """Seconds on the device's clock."""
    time.sleep(seconds / SPEED)


def parse(text):
    return dict(urllib.parse.parse_qsl(text, keep_blank_values=True))


def wait(cond, timeout=20.0, step=0.01):
    end = time.monotonic() + timeout / SPEED

    while time.monotonic() < end:
        value = cond()

        if value:
            return value

        time.sleep(step)

    raise AssertionError("timeout")


class Device:
    """One emulated controller with its own flash, button and radio environment."""
    ids = itertools.count(1)

    def __init__(self):
        self.shift = 20000 + os.getpid() % 200 * 100 + next(Device.ids)
        self.host = f"127.0.0.1:{self.shift + 80}"
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = pathlib.Path(self.tmp.name)
        (self.dir / "eeprom").write_bytes(b"\xff" * 4096)
        self.networks("HomeNet\tsecret pass&1=%\t-50\nCafé\t-\t-70\n")
        self.proc = None
        self.start()

    def networks(self, text):
        (self.dir / "networks").write_text(text)

    def set(self, name, value):
        tmp = self.dir / (name + ".tmp")
        tmp.write_text(str(value))
        tmp.replace(self.dir / name)

    def get(self, name):
        p = self.dir / name
        return p.read_text() if p.exists() else ""

    def start(self):
        self.log = open(self.dir / "log", "ab")
        self.console, terminal = pty.openpty()  # the emulated UART blocks on anything else
        self.proc = subprocess.Popen([BINARY, "-s", str(self.shift), "-l", "-i", "lo", "-S", "64", "-L", "0"], cwd=self.dir,
                                     stdin=terminal, stdout=self.log, stderr=subprocess.STDOUT, env={**os.environ, "STC_EMU_SPEED": str(SPEED)})
        os.close(terminal)
        wait(self.up, 60)

    def up(self):
        try:
            socket.create_connection(("127.0.0.1", self.shift + 80), 0.2).close()
            return True
        except OSError:
            return False

    def stop(self):
        if self.proc.poll() is None:
            self.proc.kill()

        self.proc.wait()
        os.close(self.console)
        self.log.close()

    def restart(self):
        self.stop()
        self.start()

    def exited(self):
        return self.proc.poll() is not None

    def serial(self, line):
        os.write(self.console, line.encode() + b"\n")

    def output(self):
        return (self.dir / "log").read_text(errors="replace")

    def press(self, seconds):
        self.set("button", 1)
        sleep(seconds)
        self.set("button", 0)

    def open_window(self):
        self.press(3.3)
        wait(lambda: parse(Client(self.host).http("GET", "/pair/status")[1])["open"] == "1")

    def paired(self):
        self.open_window()
        client = Client(self.host)
        client.pair()
        return client

    def close(self):
        self.stop()
        self.tmp.cleanup()


class DeviceTest(unittest.TestCase):
    def setUp(self):
        self.d = Device()
        self.addCleanup(self.d.close)

    def tearDown(self):
        self.assertFalse(self.d.exited(), "the firmware crashed:\n" + self.d.output()[-2000:])


class Pairing(DeviceTest):
    def test_factory_state_exposes_nothing(self):
        c = Client(self.d.host)
        self.assertEqual(c.http("GET", "/pair/status"), (200, "v=2&open=0&paired=0"))
        self.assertEqual(c.http("POST", "/pair/begin", form({"pub": "09" + "00" * 31})), (403, "closed"))
        self.assertEqual(c.http("GET", "/auth/nonce"), (403, "unpaired"))

        for path in ("/control", "/debug/query", "/config/wifi", "/factory-reset", "/restart", "/log", "/update", "/pair/forget"):
            self.assertEqual(c.http("POST", path, "enabled=true")[0], 403, path)
            self.assertEqual(c.http("GET", path)[0], 404, path)

    def test_short_press_does_nothing(self):
        self.d.press(1.0)
        sleep(0.2)
        self.assertEqual(Client(self.d.host).http("GET", "/pair/status")[1], "v=2&open=0&paired=0")

    def test_bounce_does_not_end_a_long_press(self):
        for _ in range(3):
            self.d.set("button", 1)
            sleep(1.1)
            self.d.set("button", 0)
            sleep(0.008)

        self.d.set("button", 1)
        sleep(0.1)
        self.d.set("button", 0)
        wait(lambda: "open=1" in Client(self.d.host).http("GET", "/pair/status")[1])

    def test_window_is_for_one_phone_and_survives_restart(self):
        c = self.d.paired()
        self.assertEqual(c.http("GET", "/pair/status")[1], "v=2&open=0&paired=1")

        with self.assertRaises(ProtocolError):
            Client(self.d.host).pair()

        self.assertEqual(c.call("/debug/query")[0], 200)
        self.d.restart()
        self.assertEqual(c.call("/debug/query")[0], 200)

    def test_bad_public_keys(self):
        self.d.open_window()
        c = Client(self.d.host)

        for pub in ("", "00", "zz" * 32, "00" * 32, "01" + "00" * 31, "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", "09" * 33):
            self.assertEqual(c.http("POST", "/pair/begin", form({"pub": pub})), (400, "invalid"), pub)

        c.pair()  # the window is still open

    def test_four_phones_then_the_oldest_goes(self):
        phones = [self.d.paired() for _ in range(5)]
        self.assertEqual([p.slot for p in phones], [0, 1, 2, 3, 0])

        for p in phones[1:]:
            self.assertEqual(p.call("/log")[0], 200)

        with self.assertRaises(ProtocolError):
            phones[0].call("/log")

    def test_forget(self):
        a, b = self.d.paired(), self.d.paired()
        self.assertEqual(a.call("/pair/forget"), (204, ""))

        with self.assertRaises(ProtocolError):
            a.call("/log")

        self.assertEqual(b.call("/pair/forget", {"all": 1}), (204, ""))
        self.assertEqual(b.http("GET", "/pair/status")[1], "v=2&open=0&paired=0")

    def test_factory_reset_by_button(self):
        c = self.d.paired()
        self.assertEqual(c.call("/control", {"controlValue": 295})[0], 204)
        self.d.press(10.5)
        wait(self.d.exited)
        self.d.start()
        self.assertEqual(c.http("GET", "/pair/status")[1], "v=2&open=0&paired=0")
        c = self.d.paired()
        self.assertEqual(parse(c.call("/debug/query")[1])["controlValue"], "293.15")
        events = [e.split(",")[2] for e in c.call("/log")[1].rstrip(";").split(";")]
        self.assertEqual(events, ["3", "2", "1"])  # paired, window opened, reset

    def test_factory_reset_by_app(self):
        c = self.d.paired()
        self.assertEqual(c.call("/factory-reset"), (204, ""))
        wait(self.d.exited)
        self.d.start()
        self.assertEqual(c.http("GET", "/pair/status")[1], "v=2&open=0&paired=0")

    def test_corrupted_key_store_means_unpaired(self):
        self.d.paired()
        self.d.stop()
        raw = bytearray((self.d.dir / "eeprom").read_bytes())
        at = raw.index(bytes([0xA6, 1]))
        raw[at + 10] ^= 1
        (self.d.dir / "eeprom").write_bytes(raw)
        self.d.start()
        self.assertIn("paired=0", Client(self.d.host).http("GET", "/pair/status")[1])


class Calls(DeviceTest):
    def setUp(self):
        super().setUp()
        self.c = self.d.paired()

    def raw(self, path, header, body):
        return self.c.http("POST", path, body, {"Authorization": header})

    def test_replay_wrong_path_tampering_and_lockout(self):
        c = self.c
        n, x = c.nonce(), os.urandom(16)
        header, body = seal_request(c.key, c.slot, n, x, "/control", b"slope=1.5")
        status, reply = self.raw("/control", header, body)
        self.assertEqual((status, open_response(c.key, n, x, reply)), (200, (204, "")))

        self.assertEqual(self.raw("/control", header, body)[0], 401)      # 1: replay
        n = c.nonce()
        header, body = seal_request(c.key, c.slot, n, x, "/control", b"slope=1.6")
        self.assertEqual(self.raw("/restart", header, body)[0], 401)      # 2: other path
        flipped = body[:-1] + ("0" if body[-1] != "0" else "1")
        self.assertEqual(self.raw("/control", header, flipped)[0], 401)   # 3: changed
        self.assertEqual(self.raw("/control", header.replace("k=0", "k=1"), body)[0], 401)  # 4: unused slot
        self.assertEqual(self.raw("/control", "", "enabled=true")[0], 401)  # 5
        status, text = self.raw("/control", header, body)
        self.assertEqual((status, text), (429, "locked"))
        self.assertEqual(self.raw("/debug/query", header, body)[0], 429)
        self.d.restart()                                                  # the lockout is per boot
        self.assertEqual(parse(c.call("/debug/query")[1])["slope"], "1.50")
        self.assertEqual(self.raw("/control", header, body)[0], 401)      # nonce of the previous boot

    def test_reply_is_bound_to_the_request(self):
        c = self.c
        n, x = c.nonce(), os.urandom(16)
        header, body = seal_request(c.key, c.slot, n, x, "/log", b"")
        _, reply = self.raw("/log", header, body)

        with self.assertRaises(ProtocolError):
            open_response(c.key, n, os.urandom(16), reply)

        with self.assertRaises(ProtocolError):
            open_response(c.key, n, x, reply.replace("200:", "204:"))

        with self.assertRaises(ProtocolError):
            open_response(c.key, n, x, "204:" + body)  # reflected request

    def test_garbage(self):
        # one failure costs nothing, five lock: stay below by succeeding in between
        for header, body in (("STC2", ""), ("STC2 k=9,n=" + "0" * 32 + ",c=" + "0" * 32, "00" * 16), ("Basic YTpi", "x"), ("STC2 " + "k" * 4000, "00")):
            self.assertEqual(self.raw("/control", header, body)[0], 401)
            self.assertEqual(self.c.call("/log")[0], 200)

        s = socket.create_connection(("127.0.0.1", int(self.d.host.split(":")[1])))
        s.sendall(b"POST /control HTTP/1.1\r\nHost: x\r\nContent-Length: 4000000000\r\n\r\nabc")
        s.close()
        self.assertEqual(self.c.call("/log")[0], 200)

    def test_control_is_all_or_nothing(self):
        q = lambda: parse(self.c.call("/debug/query")[1])
        self.assertEqual(self.c.call("/control", {"controlValue": 294.15, "slope": 1.2, "enabled": "true"}), (204, ""))
        self.assertEqual((q()["controlValue"], q()["enabled"]), ("294.15", "true"))

        for bad in ({"controlValue": 290, "slope": 0}, {"controlValue": "nan"}, {"controlValue": 21}, {"slope": 99}, {"enabled": "1"},
                    {"weekly": "01"}, {"weekly": "2" * 168}, {"weekly": "0" * 169}, {"tz": "x"}, {"tz": "A" * 60}, {"tz": "UTC0;reboot"}, {"nosuch": 1}):
            self.assertEqual(self.c.call("/control", bad), (400, "invalid"), bad)
            self.assertEqual((q()["controlValue"], q()["slope"]), ("294.15", "1.20"))

    def test_schedule_follows_local_monday_first_time(self):
        self.c.call("/config/sensor", {"sensor": "NTC10K", "eich": ""})

        def control_temperature(offset_hours, weekly):
            tz = f"<XXX>{-offset_hours}"  # POSIX: positive is west
            fields = {"tz": tz, "weekly": weekly, "nightly": "0" * 168, "enabled": "true", "slope": 1,
                      "noControlValue": 293.15, "controlValue": 294.15, "nightValue": 290.15}
            self.assertEqual(self.c.call("/control", fields)[0], 204)
            sleep(0.1)
            v = parse(self.c.call("/debug/listen")[1])
            return round(float(v["controlTemperature"]) - float(v["sensorTemperature"]), 1)

        for offset in (0, 5, -7, 12):
            t = time.gmtime(time.time() + offset * 3600)
            hour = t.tm_wday * 24 + t.tm_hour  # tm_wday: Monday is 0, as in the app
            only_now = "".join("1" if i == hour else "0" for i in range(168))
            self.assertEqual(control_temperature(offset, only_now), -2.0, offset)
            self.assertEqual(control_temperature(offset, only_now.translate({48: 49, 49: 48})), 6.0, offset)

    def test_sensor(self):
        c = self.c
        self.assertEqual(c.call("/config/sensor", {"sensor": "PT1000", "eich": ""})[0], 200)
        self.assertEqual(c.call("/config/sensor", {"sensor": "NTC10K", "eich": "298.15 10000 323.15 3600"})[0], 200)
        self.assertEqual(parse(c.call("/debug/query")[1])["sensor"], "NTC10K")

        for bad in ({"sensor": "NTC11K"}, {"sensor": ""}, {}, {"sensor": "NTC10K", "eich": "25"}, {"sensor": "NTC10K", "eich": "50 3600"}, {"sensor": "NTC10K", "eich": "323.15 100000 323.15 100000"}):
            self.assertEqual(c.call("/config/sensor", bad)[0], 400, bad)
            self.assertEqual(parse(c.call("/debug/query")[1])["sensor"], "NTC10K")

        self.assertEqual(c.call("/config/sensor", {"sensor": "UNKNOWN"})[0], 200)

    def test_every_sensor_at_every_reading(self):
        """No reading, however absurd, may crash the box or leave a wild duty cycle."""
        names = "NTC1K NTC2K NTC5K NTC10K NTC20K PT100 PT500 PT1000 NI100 NI500 NI1000 NI1000TK5000 KTY1K KTY2K QAC31".split()
        self.c.call("/control", {"enabled": "true"})

        for name in names:
            self.assertEqual(self.c.call("/config/sensor", {"sensor": name})[0], 200, name)

            for adc in (0, 1, 300, 700, 1022, 1023):
                self.d.set("adc", adc)
                sleep(0.03)
                v = parse(self.c.call("/debug/listen")[1])

                for i in "123":
                    self.assertTrue(0 <= float(v["controlFrequency" + i]) <= 1, (name, adc, v))

    def test_relay_lets_go_when_the_sensor_is_missing(self):
        self.d.set("adc", 512)
        self.c.call("/config/sensor", {"sensor": "NTC10K"})
        self.c.call("/control", {"enabled": "true"})
        wait(lambda: self.d.get("relay") == "1")
        self.d.set("adc", 1023)
        wait(lambda: self.d.get("relay") == "0", 30)

    def test_input_detection(self):
        for t in ("P1", "P5", "P10", "N2", "N10", "N20"):
            for adc in (0, 1, 512, 1023):
                self.d.set("adc", adc)
                status, text = self.c.call("/config/input", {"type": t})
                self.assertEqual(status, 200)
                self.assertIn("&QAC31=", text)

        self.assertEqual(self.c.call("/config/input", {"type": "P7"})[0], 400)

    def test_mqtt_server_that_hangs_up(self):
        """The box must not call it again and again without a pause."""
        logins = []

        def serve(server):
            while True:
                try:
                    connection, _ = server.accept()
                except OSError:
                    return  # the test is over
                with connection, contextlib.suppress(OSError):
                    login = connection.recv(512)
                    if login:
                        logins.append(login)
                        connection.sendall(b"\x20\2\0\0")  # welcome
                        connection.recv(512)  # the subscription
                        # a reset, because the host network code does not notice a normal end
                        connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))

        with socket.create_server(("127.0.0.1", 0)) as server:
            threading.Thread(target=serve, args=(server,), daemon=True).start()
            self.c.call("/config/wifi", {"ssid": "HomeNet", "pass": "secret pass&1=%"})
            self.c.call("/config/mqtt", {"server": "127.0.0.1", "port": server.getsockname()[1], "user": "me", "pass": "x"})
            wait(lambda: logins, 60)
            time.sleep(6)  # 24 s for the box

        self.assertTrue(2 <= len(logins) <= 6, len(logins))
        # the same id each time, and one that others cannot know
        ids = {login[14:14 + login[13]] for login in logins}
        self.assertEqual(len(ids), 1)
        self.assertRegex(ids.pop().decode(), r"^stc[0-9a-f]{9,16}$")

    def test_mqtt_settings(self):
        c = self.c
        ok = {"server": "mqtt.example.org", "port": 8883, "user": "me", "pass": "p&=% ü"}

        for bad in ({"port": 1883}, {"port": 0}, {"port": 70000}, {"server": "a b"}, {"server": ""}, {"user": ""}, {"user": "a/b"}, {"user": "#"},
                    {"user": "u" * 32}, {"pass": "p" * 64}):
            self.assertEqual(c.call("/config/mqtt", {**ok, **bad})[0], 400, bad)

        # local broker without TLS, on a port where nobody listens
        self.assertEqual(c.call("/config/mqtt", {**ok, "server": "127.0.0.1", "port": 9})[0], 204)
        q = parse(c.call("/debug/query")[1])
        self.assertEqual((q["mqtt.server"], q["mqtt.port"], q["mqtt.user"]), ("127.0.0.1", "9", "me"))
        self.assertNotIn("p&=%", str(q))
        self.assertIn("p&=% ü".encode(), (self.d.dir / "eeprom").read_bytes())
        self.assertEqual(c.call("/config/mqtt"), (204, ""))
        self.assertNotIn("p&=% ü".encode(), (self.d.dir / "eeprom").read_bytes())

    def test_button_works_while_a_dead_broker_blocks_the_loop(self):
        with socket.create_server(("127.0.0.1", 0)) as dead:  # accepts and says nothing
            self.c.call("/config/wifi", {"ssid": "HomeNet", "pass": "secret pass&1=%"})
            self.c.call("/config/mqtt", {"server": "127.0.0.1", "port": dead.getsockname()[1], "user": "me", "pass": "x"})
            wait(lambda: "state=connected" in self.c.call("/wifi/status")[1], 15)
            wait(lambda: self.d.get("ap") == "", 35)  # MQTT waits for the end of the setup
            dead.settimeout(10)
            dead.accept()
            self.d.press(3.3)  # over before the 5 s timeout of the broker connection
            wait(lambda: "open=1" in Client(self.d.host).http("GET", "/pair/status")[1], 15)

    def test_log(self):
        self.c.call("/config/sensor", {"sensor": "PT1000"})
        entries = [e.split(",") for e in self.c.call("/log")[1].rstrip(";").split(";")]
        self.assertEqual([e[2] for e in entries], ["8", "3", "2"])
        self.assertEqual([int(e[0]) for e in entries], [3, 2, 1])
        self.assertTrue(all(abs(int(e[1]) - time.time()) < 60 for e in entries))

        for _ in range(40):
            self.c.call("/config/sensor", {"sensor": "PT1000"})

        entries = [e.split(",") for e in self.c.call("/log")[1].rstrip(";").split(";")]
        self.assertEqual([int(e[0]) for e in entries], list(range(43, 11, -1)))

    def test_console_is_locked_and_secrets_stay_out_of_the_log(self):
        self.d.serial("SENSOR PT1000")
        wait(lambda: "console locked" in self.d.output())
        self.assertEqual(parse(self.c.call("/debug/query")[1])["sensor"], "UNKNOWN")
        self.c.call("/config/wifi", {"ssid": "HomeNet", "pass": "secret pass&1=%"})
        self.assertNotIn("secret", self.d.output())

    def test_update_is_refused_without_a_signing_key(self):
        self.assertEqual(self.c.call("/update")[0], 501)


class Setup(DeviceTest):
    """The first-time flow of the app: button, access point, pair, Wi-Fi, done."""

    def scan(self, c):
        def poll():
            r = parse(c.call("/wifi/scan")[1])
            return r if "n" in r else None

        return wait(poll)

    def test_onboarding(self):
        self.d.open_window()
        self.assertRegex(self.d.get("ap"), r"^STC-Setup-[0-9A-F]{4} auth=0$")
        c = Client(self.d.host)
        c.pair()
        self.assertEqual(c.call("/wifi/status"), (200, "state=idle"))

        r = self.scan(c)
        self.assertEqual(r, {"n": "2", "s0": "HomeNet", "r0": "-50", "e0": "1", "s1": "Café", "r1": "-70", "e1": "0"})

        for ssid, password, expect in (("Nowhere", "x", "notfound"), ("HomeNet", "wrong", "refused"), ("HomeNet", "secret pass&1=%", "connected")):
            self.assertEqual(c.call("/config/wifi", {"ssid": ssid, "pass": password}), (204, ""))
            state = wait(lambda: (lambda s: s if s["state"] != "connecting" else None)(parse(c.call("/wifi/status")[1])))
            self.assertEqual(state["state"], expect)
            self.assertNotEqual(self.d.get("ap"), "", "the access point must stay up for the answer")

        self.assertEqual(state["ip"], "127.0.0.1")
        wait(lambda: self.d.get("ap") == "", 33)  # 30 s grace
        self.assertEqual(c.call("/wifi/status")[1], "state=connected&ip=127.0.0.1")
        self.d.restart()
        wait(lambda: "state=connected" in c.call("/wifi/status")[1])

        self.d.open_window()  # on the network now: a second phone pairs without the access point
        self.assertEqual(self.d.get("ap"), "")

    def test_too_long_names(self):
        c = self.d.paired()

        for bad in ({"ssid": "", "pass": "x"}, {"ssid": "s" * 32, "pass": "x"}, {"ssid": "a"}, {"ssid": "a", "pass": "p" * 64}, {"ssid": "a%00b", "pass": "\0"}):
            self.assertEqual(c.call("/config/wifi", bad)[0], 400, bad)


class Upgrade(unittest.TestCase):
    def upgraded(self, mqtt_server):
        d = Device()
        self.addCleanup(d.close)
        d.stop()
        old = bytearray(b"\xff" * 880)
        old[0:8] = b"HomeNet\0"
        old[32:48] = b"secret pass&1=%\0"
        struct.pack_into("<dd", old, 96, 1.01, 0.002)
        old[112] = 3  # NTC10K
        struct.pack_into("<ddd", old, 120, 3950.0, 10000.0, 298.15)
        old[144] = 1
        struct.pack_into("<dddd", old, 152, 293.15, 295.15, 290.15, 1.3)
        old[184:520] = b"\1" * 168 + b"\0" * 168
        old[520:521 + len(mqtt_server)] = mqtt_server + b"\0"
        struct.pack_into("<H", old, 776, 65535)
        old[778:781] = b"me\0"
        old[810:813] = b"pw\0"
        (d.dir / "eeprom").write_bytes(old + b"\xff" * (4096 - 880))
        d.start()
        return d.paired()

    def test_login_for_the_first_server_is_dropped(self):
        # it is switched off, and its name could fall into other hands
        q = parse(self.upgraded(b"mqtt.bavartec.de").call("/debug/query")[1])
        self.assertEqual((q["mqtt.server"], q["mqtt.port"], q["mqtt.user"], q["sensor"]), ("mqtt.cartain.de", "8883", "", "NTC10K"))

    def test_settings_of_the_2019_firmware_survive(self):
        c = self.upgraded(b"mqtt.invalid")
        q = parse(c.call("/debug/query")[1])
        self.assertEqual((q["sensor"], q["enabled"], q["controlValue"], q["slope"], q["adccal.slope"], q["mqtt.port"], q["mqtt.user"], q["tz"]),
                         ("NTC10K", "true", "295.15", "1.30", "1.0100", "8883", "me", "CET-1CEST,M3.5.0,M10.5.0/3"))
        self.assertIn("state=connected", c.call("/wifi/status")[1])


def flatten(suite):
    for item in suite:
        if isinstance(item, unittest.TestSuite):
            yield from flatten(item)
        else:
            yield item


def main():
    """Every test has its own device and mostly waits for it, so they run side by side."""
    loader = unittest.defaultTestLoader
    here = sys.modules[__name__]
    tests = list(flatten(loader.loadTestsFromNames(sys.argv[1:], here) if len(sys.argv) > 1 else loader.loadTestsFromModule(here)))

    def run(test):
        result = unittest.TestResult()
        start = time.monotonic()
        test.run(result)
        return test, result, time.monotonic() - start

    failed = 0

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(16, 2 * (os.cpu_count() or 1))) as pool:
        for test, result, seconds in pool.map(run, tests):
            print("ok  " if result.wasSuccessful() else "FAIL", f"{seconds:5.1f} s", test.id().removeprefix("__main__."))

            for _, trace in result.failures + result.errors:
                failed += 1
                print(trace)

    print(f"{len(tests)} tests, {failed} failures")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
