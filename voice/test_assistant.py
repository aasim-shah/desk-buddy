"""Run: voice/.venv/bin/python -m unittest discover -s voice"""
import json, os, socket, stat, sys, tempfile, threading, time, types, unittest
from unittest import mock
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import assistant as a

FAKE_CLAUDE = """#!%s
import json, os, sys
open(os.environ["STARTS"], "a").write("x")
for line in sys.stdin:
    q = json.loads(line)["message"]["content"].split("] ", 1)[1]
    flag = os.environ["STARTS"] + ".died"
    if q == "die once" and not os.path.exists(flag):
        open(flag, "w"); sys.exit(1)
    print(json.dumps({"type": "result", "result": "re: " + q}), flush=True)
""" % sys.executable


class Claude(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        exe = os.path.join(self.dir.name, "claude")
        with open(exe, "w") as f:
            f.write(FAKE_CLAUDE)
        os.chmod(exe, stat.S_IRWXU)
        self.starts = os.path.join(self.dir.name, "starts")
        env = mock.patch.dict(os.environ, PATH=self.dir.name + os.pathsep + os.environ["PATH"], STARTS=self.starts)
        env.start()
        self.addCleanup(self.dir.cleanup)
        self.addCleanup(env.stop)
        self.claude = a.ClaudeCli("sonnet")
        self.addCleanup(self.claude.stop)

    def test_restarts_after_the_20th_answer_not_before_the_21st(self):
        for i in range(20):
            self.assertEqual(self.claude.ask(f"q{i}"), f"re: q{i}")
        self.assertEqual(self.claude.asked, 0)      # the new one is already running
        self.assertEqual(self.claude.ask("next"), "re: next")
        self.assertEqual(os.path.getsize(self.starts), 2)

    def test_asks_again_when_claude_dies(self):
        self.assertEqual(self.claude.ask("die once"), "re: die once")


class WaitingWork(unittest.TestCase):
    def test_question_first_and_newest_live_only(self):
        w = a.Work()
        w.put("live", 1); w.put("draft", 2)
        self.assertEqual(w.get(), ("draft", 2))
        w.put("said", 3); w.put("question", 4); w.put("live", 5)
        self.assertEqual([w.get() for _ in range(3)], [("question", 4), ("said", 3), ("live", 5)])

    def test_finished_sentence_drops_old_live_text(self):
        w = a.Work()
        w.put("live", 1); w.put("said", 2)
        self.assertEqual(w.get(), ("said", 2))
        self.assertIsNone(w.live)

    def test_health(self):
        w, board = a.Work(), types.SimpleNamespace(alive=time.monotonic())
        self.assertTrue(a.healthy(board, w))
        w.since -= 200                              # working on one thing for 200 s
        self.assertFalse(a.healthy(board, w))
        threading.Thread(target=w.get, daemon=True).start()
        time.sleep(0.1)
        self.assertTrue(a.healthy(board, w))        # waiting is fine, however long
        board.alive -= 100
        self.assertFalse(a.healthy(board, w))

    def test_watchdog_message(self):
        with tempfile.TemporaryDirectory(dir="/tmp") as d, socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            s.bind(d + "/n"); s.settimeout(3)
            with mock.patch.dict(os.environ, NOTIFY_SOCKET=d + "/n", WATCHDOG_USEC="1"):
                a.watchdog(lambda: True)
            self.assertEqual(s.recv(50), b"WATCHDOG=1")


class Parsing(unittest.TestCase):
    def packet(self, seq):
        p = bytearray(b"\xa5\x5a" + bytes([seq, 0, 0, 0, 0]) + bytes(a.FRAMES // 2))
        return bytes(p) + bytes([sum(p[2:]) & 255])

    def test_damaged_packet_is_skipped(self):
        link = a.Link()
        bad = bytearray(self.packet(1)); bad[50] ^= 1
        got = [p[2] for p in link._parse(b"noise" + self.packet(0) + bytes(bad) + self.packet(2))]
        self.assertEqual(got, [0, 2])
        self.assertEqual(link.lost, 1)

    def test_wake_phrase(self):
        self.assertEqual(a.after_wake("So, hey bro, what time is it?"), "what time is it?")
        self.assertEqual(a.after_wake("Hey, bro."), "")
        self.assertEqual(a.after_wake("Hey bro look right."), "look right.")
        for text in ("My bro is here.", "Hey brother, how are you?", "Hey, broken again.", "Hey Claude, look up."):
            self.assertIsNone(a.after_wake(text), text)


class HeadMoves(unittest.TestCase):
    def test_orders(self):
        for text, want in {"Turn left.": ["left"], "look up": ["up"], "Look down, please.": ["down"], "Can you look to the right?": ["right"],
                           "Turn your head left": ["left"], "Turn right a little": ["right"], "look up and left": ["up", "left"],
                           "Look straight ahead.": ["center"], "Look at the center": ["center"], "turn your head up": ["up"],
                           "Look write.": ["right"], "look let.": ["left"], "look uh right.": ["right"], "Uh look it down.": ["down"]}.items():
            self.assertEqual((a.head_moves(text) or [None])[0], want, text)

    def test_questions_go_to_claude(self):
        for text in ("How do I turn left on a bike?", "What is left?", "Look up the capital of France", "Turn up the volume", "turn up",
                     "Which way is right?", "look left and right", "", "Is it right?", "Stop moving.", "Turn down"):
            self.assertIsNone(a.head_moves(text), text)


class Voice(unittest.TestCase):
    def setUp(self):
        self.voice = a.ElevenSpeech("secret", "v", "m")
        self.voice.backup = lambda text: iter([b"piper"])

    def test_streams(self):
        with mock.patch.object(self.voice, "_stream", return_value=iter([b"ab", b"cd"])):
            self.assertEqual(list(self.voice("Hello")), [b"ab", b"cd"])

    def test_backup_and_no_new_try_for_a_while(self):
        with mock.patch.object(self.voice, "_stream", side_effect=RuntimeError("401 secret")) as stream, mock.patch("builtins.print") as out:
            self.assertEqual(list(self.voice("Hello")), [b"piper"])
            self.assertEqual(list(self.voice("Hello")), [b"piper"])
            self.assertEqual(stream.call_count, 1)
            self.assertNotIn("secret", str(out.call_args))

    def test_voice_of_the_language_then_the_usual_one(self):
        self.voice.voices = {"hi": "h"}
        used = []
        def stream(text, voice):
            used.append(voice)
            if voice == "h" and len(used) > 1:
                raise OSError("timed out")
            yield b"ab"
        with mock.patch.object(self.voice, "_stream", stream), mock.patch("builtins.print"):
            for language in ("hi", "hi", "ur", "en"):
                self.assertEqual(list(self.voice("Hello", language)), [b"ab"])
        self.assertEqual(used, ["h", "h", "v", "v", "v"])
        self.assertEqual(self.voice.broken_until, 0)

    def test_break_in_the_middle_is_not_repeated(self):
        def broken(text, voice):
            yield b"ab"
            raise OSError("lost")
        with mock.patch.object(self.voice, "_stream", broken), mock.patch("builtins.print"):
            self.assertEqual(list(self.voice("Hello")), [b"ab"])


class OtherLanguages(unittest.TestCase):
    def test_head_orders(self):
        for text, way in {"بائیں دیکھو": "left", "دائیں دیکھو۔": "right", "اوپر دیکھیں۔": "up", "نیچے دیکھو": "down", "سامنے دیکھو": "center",
                          "Left. دیکھو۔": "left", "دائیںSEE.": "right", "बाएँ देखो।": "left", "बायें मुड़ो": "left", "दाएं देखो": "right", "ऊपर देखो": "up",
                          "नीचे देखें।": "down", "सामने देखो।": "center", "अपना सिर ऊपर करो": "up", "بائیں": "left"}.items():
            self.assertEqual((a.head_moves(text, True) or [None])[0], [way], text)
        for text in ("پاکستان کا دارالحکومت کیا ہے؟", "भारत की राजधानी क्या है?", "اوپر کیا ہے؟", "ٹھیک ہے"):
            self.assertIsNone(a.head_moves(text, True), text)

    def test_choosing_a_language(self):
        for text, code in {"Speak Urdu.": "ur", "Can you talk in Hindi, please?": "hi", "switch to English": "en", "speak or do": "ur", "Switch uh handy.": "hi", "Switch handy.": "hi", "speak Uruguay.": "ur", "Speak Hinglish.": "mix", "speak mix": "mix", "talk in mixed Hindi and English": "mix", "Hinglish में बोलो": "mix", "speaker do.": "ur", "switch to Udo": "ur", "speak our do": "ur", "speak her do": "ur",
                           "انگلش میں بولو": "en", "English में बोलो।": "en", "अंग्रेजी में बोलो।": "en", "ہندی میں بات کرو": "hi", "उर्दू में बोलो": "ur"}.items():
            self.assertEqual(a.language_order(text), code, text)
        self.assertEqual(a.language_order("speak English", "en"), "mix")
        self.assertEqual(a.language_order("speak English", "hi"), "en")
        self.assertEqual(a.language_order("speak Hindi", "en"), "hi")
        for text in ("Do you speak Urdu?", "What is Urdu?", "کیا آپ اردو بول سکتے ہیں؟", "look up", "English"):
            self.assertIsNone(a.language_order(text), text)

    def test_sleep(self):
        for text in ("سو جاؤ", "सो जाओ।", "Go to sleep."):
            self.assertTrue(a.sleep_order(text), text)
        self.assertFalse(a.sleep_order("مجھے سونا ہے"))


class Conversation(unittest.TestCase):
    def test_follow_up(self):
        w, now = a.Awake(), time.time()
        self.assertFalse(w.follow_up("look left", now))         # asleep
        w.called(); w.stay(a.Awake.STAY)
        for text in ("look left", "Right.", "now up", "What time is it?", "Go to sleep."):
            self.assertTrue(w.follow_up(text, now), text)
        for text in ("", "Yeah.", "Mm."):
            self.assertFalse(w.follow_up(text, now), text)
        self.assertFalse(w.follow_up("look left", now + a.Awake.STAY + 1))    # too late
        self.assertTrue(w.still_talking(now))
        self.assertFalse(w.still_talking(now + a.Awake.STAY + 1))
        w.sleep()
        self.assertFalse(w.follow_up("look left", now))

    def test_a_video_cannot_go_on_for_ever(self):
        w, now = a.Awake(), time.time()
        w.called(); w.stay(a.Awake.STAY)
        self.assertEqual(sum(w.follow_up("this is a video", now) for _ in range(200)), a.Awake.MOST)
        self.assertFalse(w.follow_up("this is a video", now))
        self.assertTrue(w.follow_up("look up", now))            # a head order starts the count again
        self.assertTrue(w.follow_up("and what is this", now))
        w.called()
        self.assertTrue(w.follow_up("and what is this", now))

    def test_extra_words_do_not_matter(self):
        for text, want in {"Yeah, look down.": "down", "Okay, umm, look left": "left", "Uhhh look, uh, right.": "right", "Um, yeah, okay bro, turn left please": "left",
                           "Hmm, no, look up": "up", "look look left": "left", "Look left, look left.": "left", "Alright so just look down now": "down",
                           "Look like left": "left", "Mm-hmm, look right, thank you": "right", "You know, look left": "left", "Ahh okay, look at the center": "center"}.items():
            self.assertEqual((a.head_moves(text) or [None])[0], [want], text)
        for text, want in {"Yeah, left": "left", "umm right": "right", "No, down!": "down", "okay up": "up"}.items():
            self.assertEqual((a.head_moves(text, True) or [None])[0], [want], text)
        for text in ("Yeah, right.", "Oh right", "All right.", "Okay, right.", "Yeah.", "Umm", "Yeah, don't look left", "So what is left?", "Yeah I left it there",
                     "I like that.", "Okay so how do I turn left on a bike?", "No, you are right", "Well, look up the capital of France"):
            self.assertIsNone(a.head_moves(text, True), text)
        for text in ("Yeah, go to sleep.", "Umm okay bye", "okay, stop listening bro"):
            self.assertTrue(a.sleep_order(text), text)
        self.assertEqual(a.language_order("Yeah, umm, speak Urdu"), "ur")
        self.assertTrue(a.wake_up_order("Yeah, umm, wake up bro"))
        for text, want in {"ہاں، اوپر دیکھو": "up", "ٹھیک ہے، بائیں دیکھو": "left", "हाँ, नीचे देखो": "down", "अच्छा ठीक है, दाएं देखो": "right", "Okay, left दिखो": "left", "umm, right देखो": "right"}.items():
            self.assertEqual((a.head_moves(text, True) or [None])[0], [want], text)
        for text in ("اچھا، سو جاؤ", "ठीक है, सो जाओ"):
            self.assertTrue(a.sleep_order(text), text)
        for text in ("ٹھیک ہے", "اچھا", "अच्छा, ऊपर क्या है?", "नहीं"):
            self.assertIsNone(a.head_moves(text, True), text)
        self.assertEqual(a.language_order("اچھا، ہندی میں بات کرو"), "hi")

    def test_bare_direction_only_when_awake(self):
        self.assertIsNone(a.head_moves("Right."))
        self.assertEqual(a.head_moves("Right.", True)[0], ["right"])
        self.assertIsNone(a.head_moves("What is left?", True))


class ContextTest(unittest.TestCase):
    def test_persona(self):
        import tempfile
        with tempfile.NamedTemporaryFile("w", suffix=".md", delete=False) as f:
            f.write("# Title\n\n## Who you are\nRobot\n")
        old, a.CONTEXT_FILE = a.CONTEXT_FILE, f.name
        try:
            text = a.system_prompt()
            self.assertIn("# Title", text)
            self.assertIn("Robot", text)
            self.assertIn(a.SYSTEM, text)
            a.CONTEXT_FILE = f.name + ".missing"
            self.assertEqual(a.system_prompt(), a.SYSTEM)
        finally:
            a.CONTEXT_FILE = old
            os.unlink(f.name)


class SkillsTest(unittest.TestCase):
    def test_phrases(self):
        with tempfile.TemporaryDirectory() as d:
            with open(d + "/skills.json", "w") as f:
                json.dump({"skills": [{"name": "nod", "phrases": ["nod your head", "سر ہلاؤ"], "word": "nod", "reply": ""}, {"name": "BAD NAME", "phrases": ["x"]}], "notes": ["Be funny."]}, f)
            s = a.Skills(d + "/skills.json")
            for text in ("Nod your head.", "Yeah, umm, nod your head please", "ٹھیک ہے، سر ہلاؤ"):
                self.assertEqual((s.called(text) or {}).get("name"), "nod", text)
            for text in ("", "Umm", "Why do people nod your head", "nod"):
                self.assertIsNone(s.called(text), text)
            with mock.patch.object(a, "SKILLS", s):
                self.assertIn("SKILL <name>", a.skills_prompt()); self.assertIn("Be funny.", a.skills_prompt())
            with open(d + "/skills.json", "w") as f:
                f.write("{broken")
            self.assertEqual(s.read()["skills"], [])
        self.assertEqual(a.Skills("/nowhere").read()["skills"], [])


if __name__ == "__main__":
    unittest.main()
