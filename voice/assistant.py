#!/usr/bin/env python3
"""Desk Buddy's voice server. Runs on your computer (make voice-server) or on a server (make voice-deploy).

Turns the board's microphone stream into text on this machine (Parakeet for English, Whisper for other languages), and shows it
on the OLED and on http://127.0.0.1:8765 . Saying "Hey bro" and a question, or holding BOOT
while you speak, asks Claude. English audio never leaves this machine; only questions are sent to Claude.
With an ElevenLabs key, answers are spoken by ElevenLabs, and Urdu and Hindi speech is sent there to be written down.
"""
import os
os.environ.setdefault("KMP_WARNINGS", "0")     # hide a harmless OpenMP message
import argparse, http.client, json, queue, re, secrets, select, shutil, socket, ssl, subprocess, sys, tarfile, tempfile, threading, time, unicodedata, urllib.request
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from zoneinfo import ZoneInfo

import numpy as np
import faster_whisper.transcribe as fw
from faster_whisper import WhisperModel
from faster_whisper.vad import VadOptions, get_speech_timestamps

RATE, FRAMES = 16000, 512
PACKET = 7 + FRAMES // 2 + 1
END_SILENCE, MAX_SPEECH = 0.9, 12.0     # seconds. A shorter silence cuts questions at a small pause
DRAFT_SILENCE = 0.15                    # start writing at this pause already; the text is used if nothing more is said
LIVE_EVERY = 0.7                        # seconds between live text updates while you speak (longer on a slow computer)
WEB_PORT = 8765
ASK, END, PING, INFO = 1, 2, 4, 8                # packet flags
SYSTEM = ("You are the voice of a small desk robot. Your body has a speaker, a microphone and a head that two servo motors turn "
          "left, right, up and down. You have no camera. The head moves when the person gives a short order such as 'look left'; "
          "you cannot move it in an answer, so never claim that you just did: tell them which order to say. "
          "When the person asks you to speak or switch to Urdu, Hindi, English or Hinglish (a mix), answer only SWITCH ur, SWITCH hi, SWITCH en or SWITCH mix "
          "(speech recognition may write Urdu as Uruguay, Udo or 'or do', and Hindi as handy). "
          "Start with the answer itself and stop there: a fact is a few words (for example: Paris), anything else one or two short sentences, at most 150 characters. No extra facts, plain "
          "spoken text, no markdown, no emojis. The question comes from speech recognition and often has misheard words: work "
          "out what the person most likely asked from how the words sound, and answer that. Ask back only when no "
          "sensible question fits. The time in [brackets] is the correct local time; use it only when the question "
          "needs it, and do not mention the brackets. You have no internet: for live data (weather, news, scores) say "
          "so in a few words. Never mention account details such as an email address. "
          + os.environ.get("VOICE_ABOUT", "")).strip()

HERE = os.path.dirname(os.path.abspath(__file__))
# Who the robot is. Edit persona.md to change its name and character.
CONTEXT_FILE = os.environ.get("VOICE_CONTEXT") or os.path.join(HERE, "persona.md")


def system_prompt():
    """Read again each time Claude starts (at least every 20 questions), so a change in the file needs no restart."""
    try:
        with open(CONTEXT_FILE, encoding="utf-8") as f:
            about = f.read().strip()
    except (OSError, UnicodeDecodeError):
        about = ""
    if not about:
        return SYSTEM
    return (about + "\n\n## Rules for this spoken conversation. They win over everything above.\n" + SYSTEM +
            " You have no tools here and cannot look anything up or take notes. " + skills_prompt())


def skills_prompt():
    known = SKILLS.read()
    text = ""
    if known["skills"]:
        text += ("Your skills are: " + ", ".join(k["name"] for k in known["skills"]) +
                 ". When the person asks you to do one of them, answer only SKILL <name>.")
    if known["notes"]:
        text += " Habits: " + " ".join(known["notes"])
    return text


def stamped(question):
    """The question with the local date and time (VOICE_TZ, for example Europe/London)."""
    zone = os.environ.get("VOICE_TZ")
    now = datetime.now(ZoneInfo(zone)) if zone else datetime.now().astimezone()
    return f"[{now:%A %d %B %Y, %H:%M}] {question}"


# Whisper normally processes a 30 s window even for 3 s of speech. A shorter window is about
# 4 times faster. Below 10 s it starts repeating short sentences, so 10 s is the minimum
# (36 test sentences: 30 right with 10 s, 31 with 30 s, 18 with no minimum).
_pad_or_trim, _min_window = fw.pad_or_trim, [1000]      # in 10 ms steps
fw.pad_or_trim = lambda a, length=3000, **kw: _pad_or_trim(
    a, min(length, max(_min_window[0], (a.shape[-1] + 100) // 2 * 2)), **kw)

# "Hey bro", and how Whisper sometimes spells it. WAKE_HINT makes Whisper expect it
# (28 test clips: 26 heard with the hint, 21 without).
WAKE_HINT, WAKE_WAIT = "Hey bro", 15.0      # seconds to start the question after "Hey bro" alone
WAKE = re.compile(r"\b(?:hey|hi|hello|ok|okay)\W+(?:bros?|broh|bruh|brah|brow)\b\W*", re.I)


def after_wake(text):
    """The words after the last "Hey bro", or None when it was not said."""
    found = list(WAKE.finditer(text))
    return text[found[-1].end():].strip() if found else None


# Whisper "hears" these in plain background noise.
NOISE_TEXT = {"you", "thanks for watching", "thank you for watching"}

STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
         88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
         658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
         3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
         16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
STEP_CHANGE = [-1, -1, -1, -1, 2, 4, 6, 8]


class Parakeet:
    """English speech-to-text. 160 noisy test questions with the old phrase "Hey Claude", against Whisper small:
    wake phrase heard 141 to 124 times, and about twice as fast."""

    NAME = "sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8"
    URL = f"https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/{NAME}.tar.bz2"

    def __init__(self, threads):
        import sherpa_onnx
        home = os.environ.get("VOICE_MODELS", os.path.expanduser("~/.cache/esp32-voice"))
        d = os.path.join(home, self.NAME)
        if not os.path.exists(d):
            print("Downloading speech model (first time only, 480 MB)...", flush=True)
            os.makedirs(home, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=home) as tmp:
                with urllib.request.urlopen(self.URL, timeout=60) as r, tarfile.open(fileobj=r, mode="r|bz2") as t:
                    t.extractall(tmp, filter="data")
                os.rename(os.path.join(tmp, self.NAME), d)
        with tempfile.TemporaryDirectory() as tmp:      # the phrase it should expect
            hot, vocab = os.path.join(tmp, "hot"), os.path.join(tmp, "vocab")
            with open(os.path.join(d, "tokens.txt"), encoding="utf-8") as f, open(vocab, "w", encoding="utf-8") as v:
                v.writelines(f"{line.rsplit(' ', 1)[0]}\t{-i}\n" for i, line in enumerate(f))
            with open(hot, "w") as f:
                f.write(WAKE_HINT + "\n")
            self.model = sherpa_onnx.OfflineRecognizer.from_transducer(
                tokens=os.path.join(d, "tokens.txt"), encoder=os.path.join(d, "encoder.int8.onnx"),
                decoder=os.path.join(d, "decoder.int8.onnx"), joiner=os.path.join(d, "joiner.int8.onnx"),
                num_threads=threads, model_type="nemo_transducer", decoding_method="modified_beam_search",
                # 2.5: higher hears the phrase more often, but also in "Hey, can you...".
                hotwords_file=hot, hotwords_score=2.5, modeling_unit="bpe", bpe_vocab=vocab)

    def __call__(self, audio, is_question):
        s = self.model.create_stream()
        s.accept_waveform(RATE, louder(audio))
        self.model.decode_stream(s)
        return s.result.text.strip()


class Speech:
    """Reads answers aloud on the board's speaker: Piper, a small text-to-speech model that runs
    on this machine (about 0.4 s for a short answer on one core). Gives 16 kHz 16-bit mono sound."""
    NAME = "en_US-amy-low"
    URL = "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/low/"

    def __init__(self):
        from piper_tts import PiperVoice
        home = os.path.join(os.environ.get("VOICE_MODELS", os.path.expanduser("~/.cache/esp32-voice")), "piper")
        path = os.path.join(home, self.NAME + ".onnx")
        if not os.path.exists(path):
            print("Downloading voice (first time only, 60 MB)...", flush=True)
            os.makedirs(home, exist_ok=True)
            for ext in (".onnx.json", ".onnx"):
                urllib.request.urlretrieve(self.URL + self.NAME + ext, path[:-5] + ext + ".part")
                os.rename(path[:-5] + ext + ".part", path[:-5] + ext)
        self.voice = PiperVoice.load(path)
        if self.voice.config.sample_rate != RATE:
            raise RuntimeError(f"{self.NAME} is not {RATE} Hz")

    def __call__(self, text, language="en"):
        """Pieces of sound, as they get ready. This voice knows only English."""
        for chunk in self.voice.synthesize(speakable(text)):
            yield chunk.audio_int16_bytes


def speakable(text):
    return "".join(c for c in text if unicodedata.category(c)[0] != "S" or c in "$%&+=").strip()     # no emojis


class ElevenSpeech:
    """Reads answers aloud with an ElevenLabs voice (measured: first sound after 0.2 s, Piper needs 0.6 s).
    Only the text of the answer is sent there. When it fails (no credit, no internet), Piper speaks instead."""
    HOST, PAUSE = "api.elevenlabs.io", 300      # seconds without a new try after a failure

    def __init__(self, key, voice, model, voices={}):
        """voices: other voices for some languages, {"hi": id}"""
        self.key, self.voice, self.model, self.voices = key, voice, model, voices
        self.backup, self.broken_until = None, 0

    def _stream(self, text, voice):
        link = http.client.HTTPSConnection(self.HOST, timeout=6)
        try:
            link.request("POST", f"/v1/text-to-speech/{voice}/stream?output_format=pcm_{RATE}",
                         json.dumps({"text": text, "model_id": self.model}),
                         {"xi-api-key": self.key, "Content-Type": "application/json"})
            reply = link.getresponse()
            if reply.status != 200:
                raise RuntimeError(f"ElevenLabs {reply.status}: {reply.read(200).decode(errors='replace')}")
            while piece := reply.read(8192):        # 8192 bytes or the rest, so no sample is cut in two
                yield piece[:len(piece) // 2 * 2]
        finally:
            link.close()

    def __call__(self, text, language="en"):
        text = speakable(text)
        if not text:
            return
        started = False
        choices = dict.fromkeys((self.voices.get(language, self.voice), self.voice))    # the usual voice helps out
        for voice in choices if time.time() >= self.broken_until else ():
            try:
                for piece in self._stream(text, voice):
                    started = True
                    yield piece
                if started:
                    return
                raise RuntimeError("ElevenLabs sent no sound")
            except (OSError, RuntimeError, http.client.HTTPException) as e:
                print("ElevenLabs voice", voice, "failed:", str(e).replace(self.key, "***"), flush=True)
                if started:
                    return              # do not say it all again
        if time.time() >= self.broken_until:
            self.broken_until = time.time() + self.PAUSE
        self.backup = self.backup or Speech()       # loaded only when needed: it takes 150 MB
        yield from self.backup("My online voice is not available right now." if foreign(text) else text)


def decode(packet):
    """One packet (IMA ADPCM) -> float samples in -1..1."""
    pred, index = int.from_bytes(packet[4:6], "little", signed=True), min(packet[6], 88)
    out = np.empty(FRAMES, np.float32)
    for i in range(FRAMES):
        code = (packet[7 + i // 2] >> (4 if i & 1 else 0)) & 15
        step = STEPS[index]
        delta = step >> 3
        if code & 4: delta += step
        if code & 2: delta += step >> 1
        if code & 1: delta += step >> 2
        pred = max(-32768, min(32767, pred - delta if code & 8 else pred + delta))
        index = max(0, min(88, index + STEP_CHANGE[code & 7]))
        out[i] = pred / 32768
    return out


HEAD_WORDS = {"left": "left", "let": "left", "right": "right", "write": "right", "up": "up", "down": "down", "center": "center", "centre": "center",
              "middle": "center", "straight": "center", "forward": "center", "ahead": "center", "front": "center"}
_FILL = r"(?:(?:your|the|it|head|face|to|towards?|in|at|a|bit|little|slightly|side|back) )*"
_WAY = "(?:" + "|".join(HEAD_WORDS) + ")"
HEAD_MOVE = re.compile(rf"(?:(?:please|now|can|could|will|you|just|ok|okay) )*(turn|look|move|face|tilt|rotate|point) {_FILL}"
                       rf"{_WAY}(?: (?:and |then )?{_FILL}{_WAY})*(?: (?:please|now|side|a bit|a little|slightly|for me))*")

HEAD_BARE = re.compile(rf"(?:(?:now|and|then|again|please|ok|okay|to|the|a|bit|little|more) )*{_WAY}(?: (?:now|again|please|side|a|bit|little|more))*")
SLEEP = re.compile(r"(?:ok |okay |please )?(?:go to sleep|sleep now|stop listening|good ?bye|bye(?: bye)?|that s all)(?: now| bro| please)*")

# "Wake up bruh" works without "Hey bro": the head goes down, up and back to the center.
WAKE_UP = re.compile(r"(?:(?:hey|ok|okay|please|yo) )*(?:wake ?up|woke up) (?:bros?|broh|bruh|bruv|brah|bra|brow|bru|brother)(?: (?:now|please))*")
WAKE_UP_MOVES = ["down", "center", "up", "center"]      # over the center, so it also works if the board moves in steps
WAKE_UP_PAUSE = {"down": 0.8, "up": 0.8, "center": 0.3}     # seconds for the servo before the next move


class Awake:
    """After "Hey bro" the conversation goes on without it until nobody speaks for STAY seconds.
    A video in the room could keep it going for ever, so MOST questions in a row need a new "Hey bro"."""
    STAY, MOST = 30.0, 60

    def __init__(self):
        self.until, self.left = 0, 0

    def called(self):
        self.left = self.MOST

    def stay(self, seconds):
        self.until = max(self.until, time.time() + seconds)

    def sleep(self):
        self.until = 0

    def still_talking(self, began):
        """Someone spoke, but not a question for us or not understood: no reason to fall asleep."""
        return began < self.until and self.left > 0

    def follow_up(self, text, began):
        """Is this sentence, said without "Hey bro", meant for us?"""
        if not text or began >= self.until:
            return False
        if head_moves(text, True) or sleep_order(text) or language_order(text) or SKILLS.called(text):
            self.called()                       # a video does not say this: it is really the person
            return True                         # costs nothing, so there is no limit
        if len(text.split()) < 2 or self.left <= 0:
            return False                        # "Yeah.", "Mm."
        self.left -= 1
        return True


# ---- Urdu and Hindi. ElevenLabs mixes the two scripts, so both work in both languages. ----
LANGUAGES = {   # code: name, note for Claude, reply to "speak ..."
    "en": ("English", "", "OK, English."),
    "ur": ("Urdu", "\n\n[Answer in simple everyday Urdu, written in Urdu script.]", "ٹھیک ہے، اب اردو میں بات کرتے ہیں۔"),
    "hi": ("Hindi", "\n\n[Answer in simple everyday Hindi, written in Devanagari.]", "ठीक है, अब हिंदी में बात करते हैं।"),
    "mix": ("Hinglish", "\\n\\n[Answer in natural Hinglish, the way young people talk: Hindi sentences with many common English words. "
            "Write Hindi words in Devanagari and English words in Latin letters.]", "ओके, अब Hinglish में बात करते हैं।")}
SAY_LANGUAGE = re.compile(r"speaker (do|to|due|two)|(?:(?:please|can|could|you|now|ok|okay|let s|lets) )*(?:speak|talk|switch|change|answer|reply|listen)"
                          r"(?: (?:to|in|with|me|the|language))* (urdu|ordu|erdu|urdo|udo|udu|uruguay|(?:or|our|her|are|er) do|hindi|hindy|hindu|handy|hendy|henry|windy|indie|cindy|english|hinglish|hindlish|hing lish|hin glish|(?:a )?mix(?:ed)?(?: hindi(?: and english)?)?|hindi and english)"
                          r"(?: (?:now|please|language|with|me))*")


def tokens(text):
    """Words of any script, without punctuation and spelling variants (dots, vowel marks)."""
    out = []
    for c in unicodedata.normalize("NFKD", text.lower()):
        if c in "\u093c\u0653\u0654\u0655" or "\u064b" <= c <= "\u0652" or unicodedata.category(c) == "Cf":
            continue
        c = {"\u0901": "\u0902", "ي": "ی", "ى": "ی", "ك": "ک", "ه": "ہ"}.get(c, c)
        if out and c.isalpha() and out[-1].isalpha() and c.isascii() != out[-1].isascii():
            out.append(" ")
        out.append(c if unicodedata.category(c)[0] in "LMN" else " ")
    return "".join(out).split()


def _set(words):
    return set(tokens(words))


WAYS = {"left": _set("left لیفٹ بائیں بایاں بائں लेफ्ट बाएं बाएँ बायें बाईं बायीं बायां"),
        "right": _set("right رائٹ دائیں دایاں دائں राइट दाएं दाएँ दायें दाईं दायीं दायां"),
        "up": _set("up اوپر اپر ऊपर उपर"), "down": _set("down نیچے नीचे"),
        "center": _set("center سامنے سیدھا سیدھے بیچ درمیان सामने सीधा सीधे बीच")}
WAY_FILL = _set("دیکھو دکھو दिखो دیکھیں دیکھیے دیکھئے دیکھ دیکھنا مڑو مڑیں مڑ گھومو گھومیں گھوم جاؤ جائیں کرو کریں موڑو ہو سر منہ چہرہ اپنا طرف کی کو پر میں "
                "تھوڑا ذرا پلیز اب پھر اور ہاں देखो देखें देखिए देखिये देख देखना मुड़ो मुड़ें मुड़ घूमो घूमें घूम जाओ जाएं करो करें मोड़ो हो सर सिर मुंह "
                "चेहरा अपना तरफ ओर की को पर में थोड़ा ज़रा प्लीज़ अब फिर और हां look turn see")
TONGUES = {"en": _set("english انگلش انگریزی انگلیش अंग्रेजी इंग्लिश अंग्रेज़ी"), "ur": _set("urdu اردو उर्दू"),
           "hi": _set("hindi ہندی हिंदी हिन्दी"), "mix": _set("hinglish हिंग्लिश हिंगलिश ہنگلش mix मिक्स مکس")}
TONGUE_FILL = _set("میں بولو بولیں بات کرو کریں زبان سے اب پلیز مجھ جواب دو میں में बोलो बोलें बात करो करें भाषा से अब प्लीज़ मुझ जवाब दो speak")
SLEEP_WORDS = [_set(w) for w in ("سو جاؤ", "سو جائیں", "خدا حافظ", "اللہ حافظ", "सो जाओ", "सो जाइए", "खुदा हाफिज", "अलविदा")]


def foreign(text):
    return any(c.isalpha() and ord(c) > 0x2ff for c in text)


FOREIGN_CHATTER = _set("ہاں جی اچھا اوکے بھائی برو یار نہیں بس تو ام اہ ہم ارے سنو हां हाँ जी अच्छा ओके भाई ब्रो यार नहीं बस तो अम उम आह हम्म अरे सुनो")


def foreign_order(text):
    """Its words without "yes", "okay", "umm" and the like."""
    said, out = tokens(text), []
    for i, w in enumerate(said):
        fine = {"ٹھیک": "ہے", "ठीक": "है"}
        if w in FOREIGN_CHATTER or w in CHATTER or HESITATION.fullmatch(w) or fine.get(w) == "".join(said[i + 1:i + 2]) or i and fine.get(said[i - 1]) == w:
            continue
        out.append(w)
    return out


def sleep_order(text):
    return bool(SLEEP.fullmatch(order_words(text)) or SLEEP.fullmatch(plain_words(text))) if not foreign(text) else set(foreign_order(text)) in SLEEP_WORDS


ENGLISH_AFTER = 600     # seconds after the end of a conversation: the next one starts in English again


def language_order(text, now=None):
    """"speak Urdu" -> "ur", or None when it is something else. The English recognizer writes "Hinglish" as
    "English", so "speak English" means Hinglish when the language is English already."""
    found = _language_order(text)
    return "mix" if found == now == "en" else found


def _language_order(text):
    if not foreign(text):
        said = SAY_LANGUAGE.fullmatch(plain_words(text)) or SAY_LANGUAGE.fullmatch(order_words(text))
        if not said:
            return None
        name = said[1] or said[2]
        if "mix" in name or "lish" in name and name != "english":
            return "mix"
        return "en" if name == "english" else "hi" if name[0] in "hwic" and name != "her do" else "ur"
    said = set(foreign_order(text))
    found = [code for code, names in TONGUES.items() if said & names]
    return found[0] if len(found) == 1 and len(said) > 1 and said <= TONGUES[found[0]] | TONGUE_FILL else None


class Scribe:
    """Speech-to-text by ElevenLabs, for Urdu and Hindi (measured: 0.3 to 0.6 s). Used only while the
    conversation is running in one of these languages: "Hey bro" itself is always found on this machine."""

    def __init__(self, key, model):
        self.key, self.model = key, model

    def __call__(self, audio, language):
        pcm = (louder(audio) * 32767).astype("<i2").tobytes()
        edge = secrets.token_hex(16)
        fields = {"model_id": self.model, "language_code": language, "file_format": "pcm_s16le_16", "tag_audio_events": "false",
                  "timestamps_granularity": "none"}
        body = "".join(f'--{edge}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n' for k, v in fields.items())
        body += f'--{edge}\r\nContent-Disposition: form-data; name="file"; filename="a.pcm"\r\nContent-Type: application/octet-stream\r\n\r\n'
        link = http.client.HTTPSConnection(ElevenSpeech.HOST, timeout=10)
        try:
            link.request("POST", "/v1/speech-to-text", body.encode() + pcm + f"\r\n--{edge}--\r\n".encode(),
                         {"xi-api-key": self.key, "Content-Type": "multipart/form-data; boundary=" + edge})
            reply = link.getresponse()
            data = reply.read()
        finally:
            link.close()
        if reply.status != 200:
            raise RuntimeError(f"ElevenLabs {reply.status}: {data[:200].decode(errors='replace')}".replace(self.key, "***"))
        return json.loads(data)["text"].strip()


# "uh", "uhhh", "umm", "erm", "hmm", "mm", "ahh", "ooh"
HESITATION = re.compile(r"u+h+(?:u+h+)?|u+h*m+|e+r+m*|e+h+|h+m+|m+h*m+|a+h+|o+h+")
# These change nothing in an order, wherever they are
CHATTER = set("yeah yea yep yup yes ya no nope ok okay okey kay alright well so like actually basically just please hey hi hello bro bros bruh "
              "broh buddy man dude listen wait anyway thanks".split())
NO_ORDER = re.compile(r"(?:oh|ah|yeah|yea|yes|well|ok|okay|all|so|hmm+) right")     # an answer, not a direction


def plain_words(text):
    """Lower case, without punctuation, "uh", "um" and words said twice in a row."""
    words = [w for w in re.sub(r"[^a-z ]", " ", text.lower()).split() if not HESITATION.fullmatch(w)]
    return " ".join(w for i, w in enumerate(words) if not i or w != words[i - 1])


def order_words(text):
    """plain_words without "yeah", "okay", "bro" and the like, to find an order in it."""
    words = [w for w in re.sub(r"\b(?:you know|i mean|i said|thank you)\b", " ", plain_words(text)).split() if w not in CHATTER]
    half = len(words) // 2
    if half and words[:half] == words[half:]:       # "look left, look left"
        words = words[:half]
    return " ".join(words)


class Skills:
    """Small skills: skills.json. "word" is sent to the board, where firmware/skills.cpp does it."""
    NAME = re.compile(r"[a-z][a-z0-9_]{0,19}")

    def __init__(self, path):
        self.path, self.seen, self.known = path, None, {"skills": [], "notes": []}

    def read(self):
        try:
            info = os.stat(self.path)
            changed = info.st_mtime_ns, info.st_size, info.st_ino     # two quick writes can have the same time
            if changed != self.seen:
                self.seen = changed
                with open(self.path, encoding="utf-8") as f:
                    self.known = self.clean(json.load(f))
        except (OSError, ValueError, TypeError, AttributeError, KeyError) as e:
            if not isinstance(e, FileNotFoundError):
                print("skills.json is not usable:", e, flush=True)
            self.known = {"skills": [], "notes": []}
        return self.known

    @classmethod
    def clean(cls, data):
        text = lambda t, most: " ".join(str(t).split())[:most]
        skills = [{"name": k["name"], "word": k.get("word", ""), "reply": text(k.get("reply", ""), 200),
                   "phrases": [text(p, 60) for p in k.get("phrases", [])[:12]]}
                  for k in data.get("skills", [])[:40]
                  if cls.NAME.fullmatch(k["name"]) and (not k.get("word") or cls.NAME.fullmatch(k["word"]))]
        return {"skills": skills, "notes": [text(n, 200) for n in data.get("notes", [])[:5]]}

    @staticmethod
    def _plain(text):
        return tuple(foreign_order(text)) if foreign(text) else order_words(text)

    def called(self, text):
        """The skill that this sentence asks for word by word, or None."""
        said = self._plain(text)
        return next((k for k in self.read()["skills"] if said and any(self._plain(p) == said for p in k["phrases"])), None)

    def named(self, name):
        return next((k for k in self.read()["skills"] if k["name"] == name), None)


SKILLS = Skills(os.environ.get("VOICE_SKILLS") or os.path.join(HERE, "skills.json"))


def wake_up_order(text):
    return not foreign(text) and bool(WAKE_UP.fullmatch(re.sub(r"^(?:(?:yeah|yes|no|well|so|just|alright) )+", "", plain_words(text))))


def head_moves(text, awake=False):
    """What a spoken order asks the head to do: (words for the board, text for the screen), or None when it is a
    normal question. The whole sentence must be the order, so "how do I turn left on a bike" goes to Claude.
    In a running conversation (awake) the direction alone is enough: "right"."""
    if foreign(text):
        said = foreign_order(text)
        ways = [way for word in said for way, names in WAYS.items() if word in names]
        if not awake or not ways or len(set(ways)) > 1 or not set(said) <= WAY_FILL | set().union(*WAYS.values()):
            return None
        return ways[:1], "Looking " + ("straight ahead." if ways[0] == "center" else ways[0] + ".")
    if wake_up_order(text):
        return WAKE_UP_MOVES, "I'm awake, bruh!"
    if NO_ORDER.fullmatch(" ".join(re.sub(r"[^a-z ]", " ", text.lower()).split())):
        return None
    said = order_words(text)
    order = HEAD_MOVE.fullmatch(said)
    if not order and not (awake and HEAD_BARE.fullmatch(said)):
        return None
    ways = list(dict.fromkeys(HEAD_WORDS[w] for w in said.split() if w in HEAD_WORDS))
    if {"left", "right"} <= set(ways) or {"up", "down"} <= set(ways):
        return None
    if order and order[1] == "turn" and "head" not in said and {"up", "down"} & set(ways):
        return None                 # "turn up" is more likely about the volume
    return ways, "Looking " + ("straight ahead." if ways == ["center"] else " and ".join(ways) + ".")


def encode(pcm):
    """16-bit samples -> one IMA ADPCM block for the speaker: predictor, step index, 0, then two samples per byte."""
    x = np.frombuffer(pcm, "<i2").tolist()
    if len(x) % 2:
        x.append(x[-1])
    pred, codes = x[0], []
    # Start with a step that fits this piece of sound.
    jump = max((abs(b - a) for a, b in zip(x[:32], x[1:33])), default=0)
    index = next((i for i, s in enumerate(STEPS) if s >= jump), 88)
    head = pred.to_bytes(2, "little", signed=True) + bytes((index, 0))
    for v in x:
        step, diff, code = STEPS[index], v - pred, 0
        if diff < 0:
            code, diff = 8, -diff
        delta = step >> 3
        if diff >= step: code |= 4; diff -= step; delta += step
        if diff >= step >> 1: code |= 2; diff -= step >> 1; delta += step >> 1
        if diff >= step >> 2: code |= 1; delta += step >> 2
        pred = max(-32768, min(32767, pred - delta if code & 8 else pred + delta))
        index = max(0, min(88, index + STEP_CHANGE[code & 7]))
        codes.append(code)
    return head + bytes(a | b << 4 for a, b in zip(codes[::2], codes[1::2]))


class Link:
    """Connection to the board: audio packets in, short text lines out."""

    def __init__(self):
        self.lost, self.packets, self.last, self.buf = 0, 0, None, bytearray()
        self.alive = time.monotonic()        # the main loop came by
        self.on_connect = lambda: None
        self.on_info = lambda text: None     # short messages from the board itself
        threading.Thread(target=self._heartbeat, daemon=True).start()

    def _new_connection(self):
        self.last = None
        self.buf.clear()
        print("Board connected.", flush=True)
        self.on_connect()

    def _parse(self, data):
        buf = self.buf
        buf += data
        while True:
            start = buf.find(b"\xa5\x5a")
            if start < 0:
                del buf[:-1]
                return
            del buf[:start]
            if len(buf) < PACKET:
                return
            p = bytes(buf[:PACKET])
            if sum(p[2:-1]) & 255 != p[-1]:     # damaged, or these bytes were not a real start
                del buf[:2]
                continue
            del buf[:PACKET]
            if p[3] & PING:
                continue
            if p[3] & INFO:
                self.on_info(p[4:-1].rstrip(b"\0").decode(errors="replace"))
                continue
            if self.last is not None:
                self.lost += (p[2] - self.last - 1) & 255
            self.last = p[2]
            self.packets += 1
            yield p

    def send(self, kind, text=""):
        # The OLED has plain letters and emojis: turn accents into plain letters, drop the rest.
        for a, b in (("’", "'"), ("‘", "'"), ("“", '"'), ("”", '"'), ("–", "-"), ("—", "-"), ("…", "..."), ("°", " deg")):
            text = text.replace(a, b)
        plain = "".join(c for c in unicodedata.normalize("NFKD", text)
                        if c.isascii() or (ord(c) > 0x2100 and unicodedata.category(c) == "So"))
        line = " ".join(plain.split()).encode()[:500].decode(errors="ignore")
        self._write((kind + line + "\n").encode())

    def send_sound(self, pcm):
        """16 kHz 16-bit mono sound for the speaker: an "A<bytes>" line, then the bytes (IMA ADPCM).
        Plain sound needs 32 KB/s, more than the board receives from a far-away server."""
        for i in range(0, len(pcm), 8192):
            part = encode(pcm[i:i + 8192])
            self._write(b"A%d\n" % len(part) + part, sound=True)

    def _heartbeat(self):
        while True:
            time.sleep(2)
            self.send("H")


class NetLink(Link):
    """Encrypted connection from the board (TLS 1.2 with a shared secret key).
    Whoever does not have the key cannot finish the handshake."""

    SILENT = 40     # seconds without data (the board pings every 15 s) before giving up

    def __init__(self, port, key):
        self.tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.tls.maximum_version = ssl.TLSVersion.TLSv1_2
        self.tls.set_ciphers("ECDHE-PSK-CHACHA20-POLY1305:ECDHE-PSK-AES128-CBC-SHA256")
        self.tls.set_psk_server_callback(lambda identity: key if identity == "esp32" else b"")
        self.listener = socket.create_server(("", port), backlog=8)
        self.ready, self.out = queue.Queue(), queue.Queue()
        self.slots = threading.Semaphore(8)     # strangers knocking cannot use up the server
        threading.Thread(target=self._accept, daemon=True).start()
        super().__init__()

    def _accept(self):
        while True:
            try:
                raw, _ = self.listener.accept()
            except OSError:
                time.sleep(0.5)
                continue
            if self.slots.acquire(blocking=False):
                threading.Thread(target=self._handshake, args=(raw,), daemon=True).start()
            else:
                raw.close()

    def _handshake(self, raw):
        try:
            raw.settimeout(10)
            raw.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.ready.put(self.tls.wrap_socket(raw, server_side=True))
        except (OSError, ValueError):       # wrong key, port scanner, or a lost connection
            raw.close()
        finally:
            self.slots.release()

    def packets_in(self):
        conn, heard = None, 0
        while True:
            self.alive = time.monotonic()
            try:
                new = self.ready.get(timeout=1) if conn is None else self.ready.get_nowait()
                if conn:
                    conn.close()        # the board came back on a new connection
                conn, heard = new, time.time()
                conn.settimeout(5)
                while not self.out.empty():
                    self.out.get_nowait()
                self._new_connection()
            except queue.Empty:
                if conn is None:
                    continue
            data = b""
            try:
                while not self.out.empty():
                    conn.sendall(self.out.get_nowait())
                if conn.pending() or select.select([conn], [], [], 0.03)[0]:
                    data = conn.recv(16384)
                    if not data:
                        raise OSError("closed")
                    heard = time.time()
                elif time.time() - heard > self.SILENT:
                    raise OSError("silent")
            except (OSError, ValueError):
                print("Board disconnected. Waiting for it...", flush=True)
                conn.close()
                conn = None
            yield from self._parse(data)

    def _write(self, data, sound=False):
        if sound or self.out.qsize() < 100:      # sent by packets_in, so only one thread uses the connection
            self.out.put(data)


class Page:
    """Live transcript page, only reachable from this computer. Kept in memory, not saved."""

    def __init__(self, host="127.0.0.1", quiet=False):
        self.quiet = quiet      # on a server: do not write what you say into its log
        self.items, self.state, self.live = [], "Starting", ""
        html = open(os.path.join(HERE, "page.html"), "rb").read()
        page = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                if self.headers.get("Host") not in (f"127.0.0.1:{WEB_PORT}", f"localhost:{WEB_PORT}"):
                    return self.send_error(403)
                if self.path == "/":
                    body, kind = html, "text/html; charset=utf-8"
                elif self.path == "/items":
                    body, kind = json.dumps({"state": page.state, "live": page.live, "items": page.items}).encode(), "application/json"
                else:
                    return self.send_error(404)
                self.send_response(200)
                self.send_header("Content-Type", kind)
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        server = ThreadingHTTPServer((host, WEB_PORT), Handler)
        threading.Thread(target=server.serve_forever, daemon=True).start()

    def add(self, kind, text):
        self.live = ""
        self.items = (self.items + [{"kind": kind, "text": text, "time": time.strftime("%H:%M:%S")}])[-500:]
        if self.quiet and kind != "error":
            return
        print({"said": "  ", "question": "Q:", "answer": "A:", "error": "!!"}[kind], text, flush=True)


class ClaudeCli:
    """Uses the signed-in "claude" command. One process kept running, so a question does not wait for it to start.
    It has no tools and no project files, and remembers the last questions."""

    def __init__(self, model):
        self.model, self.proc, self.asked, self.dir = model, None, 0, tempfile.mkdtemp(prefix="voice-")
        self._start()

    def _start(self):
        self.stop()
        exe = shutil.which("claude")
        if not exe:
            return
        self.proc = subprocess.Popen(
            [exe, "-p", "--safe-mode", "--tools", "", "--strict-mcp-config", "--no-session-persistence",
             "--model", self.model, "--system-prompt", system_prompt(),
             "--input-format", "stream-json", "--output-format", "stream-json", "--verbose"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, cwd=self.dir)
        self.asked, self.out = 0, queue.Queue()
        threading.Thread(target=self._read, args=(self.proc, self.out), daemon=True).start()

    @staticmethod
    def _read(proc, out):
        error = ""
        for line in proc.stdout:
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if msg.get("error_status") == 401:
                error = "Claude login refused. Make a new token: claude setup-token"
            if msg.get("type") == "result":
                if error:
                    msg.update(is_error=True, result=error)
                out.put(msg)
                error = ""
        out.put(None)       # the process ended

    def stop(self):
        if self.proc:
            self.proc.kill()
            self.proc.wait()        # otherwise it still looks alive and the retry would reuse it
            self.proc = None

    def ask(self, question):
        problem = "Claude is not set up: no claude command"
        for _ in range(2):      # if the process died or hangs, start a new one and try once more
            if self.proc is None or self.proc.poll() is not None or self.asked >= 20:
                self._start()
            if self.proc is None:
                break
            try:
                msg = {"type": "user", "message": {"role": "user", "content": stamped(question)}}
                self.proc.stdin.write(json.dumps(msg) + "\n")
                self.proc.stdin.flush()
                self.asked += 1
                result = self.out.get(timeout=20)
                text = " ".join(((result or {}).get("result") or "").split())
                if text and not result.get("is_error"):
                    if self.asked >= 20:        # forget old questions now, so the next one does not wait for the start
                        self._start()
                    return text
                problem = text or "Claude stopped"
            except queue.Empty:
                problem = "No answer from Claude. Check the internet."
            except OSError:
                problem = "Claude stopped"
            self.stop()
        raise RuntimeError(problem)


class ClaudeApi:
    """Uses an API key (ANTHROPIC_API_KEY). Remembers the last questions."""

    MODELS = {"haiku": "claude-haiku-5-5", "sonnet": "claude-sonnet-5-6", "opus": "claude-opus-5-6"}

    def __init__(self, model):
        import anthropic
        self.client = anthropic.Anthropic(timeout=20, max_retries=1)
        self.model, self.history = self.MODELS.get(model, model), []

    def ask(self, question):
        messages = self.history[-8:] + [{"role": "user", "content": stamped(question)}]
        reply = self.client.messages.create(model=self.model, max_tokens=300, system=system_prompt(), messages=messages)
        text = " ".join(" ".join(b.text for b in reply.content if b.type == "text").split())
        if not text:
            raise RuntimeError("Claude gave no answer")
        self.history = messages + [{"role": "assistant", "content": text}]
        return text

    def stop(self):
        pass


class Work:
    """Waiting audio. Questions go first, then finished sentences, then live updates and drafts."""

    def __init__(self):
        self.ready = threading.Condition()
        self.questions, self.sentences, self.live = deque(), deque(), None
        self.idle, self.since = False, time.monotonic()      # nothing is being worked on; when the current work started

    def put(self, kind, audio):
        with self.ready:
            if kind in ("live", "draft"):
                self.live = kind, audio     # only the newest one matters
            else:
                self.live = None
                (self.questions if kind == "question" else self.sentences).append(audio)
            self.ready.notify()

    def get(self):
        with self.ready:
            self.idle = True
            item = self._next()
            self.idle, self.since = False, time.monotonic()
            return item

    def _next(self):
        while True:
            if self.questions: return "question", self.questions.popleft()
            if self.sentences: return "said", self.sentences.popleft()
            if self.live is not None:
                newest, self.live = self.live, None
                return newest
            self.ready.wait()


def healthy(board, work):
    """False when the network loop or the worker hangs."""
    return time.monotonic() - board.alive < 60 and (work.idle or time.monotonic() - work.since < 120)


def watchdog(check):
    """Tells systemd every 10 s that all is well (WatchdogSec in the service file). Without that it restarts us."""
    path = os.environ.get("NOTIFY_SOCKET")
    if not path or not os.environ.get("WATCHDOG_USEC"):
        return
    address = "\0" + path[1:] if path[0] == "@" else path

    def run():
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            while True:
                if check():
                    try:
                        s.sendto(b"WATCHDOG=1", address)
                    except OSError:
                        pass
                time.sleep(10)
    threading.Thread(target=run, daemon=True).start()


def louder(audio):
    peak = np.percentile(np.abs(audio), 99.9)       # ignores single clicks
    return np.clip(audio * min(0.7 / max(peak, 1e-4), 30), -1, 1).astype(np.float32)


def main():
    ap = argparse.ArgumentParser(description="ESP32 voice assistant")
    ap.add_argument("--lang", default="en", help='spoken language: en, ur, hi... or "auto"')
    ap.add_argument("--model", default="small", help="Whisper model for other languages than English: small or medium (more accurate, 3x slower)")
    ap.add_argument("--claude-model", default="haiku")
    ap.add_argument("--listen", type=int, metavar="PORT", default=8770, help="wait for the board on this network port "
                    "(needs the secret key in VOICE_KEY)")
    ap.add_argument("--web-host", default="127.0.0.1", help="address for the live page (it has no password)")
    ap.add_argument("--quiet", action="store_true", help="do not print what is said")
    ap.add_argument("--no-speech", action="store_true", help="do not read answers aloud on the board's speaker")
    args = ap.parse_args()
    key = os.environ.get("VOICE_KEY", "")
    if not re.fullmatch(r"([0-9a-fA-F]{2}){16,32}", key):
        sys.exit("VOICE_KEY must be 32-64 characters, only 0-9 and a-f. Make one with: openssl rand -hex 32")

    try:
        page = Page(args.web_host, args.quiet)
    except OSError:
        sys.exit("Already running. Stop the other one first: pkill -f voice/assistant.py")
    parts = []                                          # board and work, once they exist
    watchdog(lambda: not parts or healthy(*parts))
    print("Loading speech model...", flush=True)
    threads = min(6, os.cpu_count() or 1)
    if args.lang == "en":
        parakeet = Parakeet(max(1, threads // 2))     # a 2-core server: 1.1 s with 1 thread, 1.2 s with 2
    else:
        try:
            whisper = WhisperModel(args.model, device="cpu", compute_type="int8", cpu_threads=threads, local_files_only=True)
        except Exception:
            print("Downloading speech model (first time only)...", flush=True)
            whisper = WhisperModel(args.model, device="cpu", compute_type="int8", cpu_threads=threads)
    lang = None if args.lang == "auto" else args.lang

    def use_whisper(audio, is_question):
        for window in ((1000, 3000) if is_question else (1000,)):     # a failed question gets a second, slower try
            _min_window[0] = window
            segs, _ = whisper.transcribe(louder(audio), language=lang, beam_size=1, temperature=0,
                                         without_timestamps=True, condition_on_previous_text=False,
                                         max_new_tokens=min(200, int(len(audio) / RATE * 12) + 20),
                                         hotwords=None if is_question else WAKE_HINT)
            text = " ".join(s.text.strip() for s in segs
                            if s.compression_ratio < 2.4 and (is_question or s.avg_logprob > -1.0)).strip()
            if text and text.lower().strip(" .!?") not in NOISE_TEXT:
                return text
        return ""

    transcribe = parakeet if args.lang == "en" else use_whisper
    transcribe(np.zeros(RATE, np.float32), False)       # warm up, so the first sentence is fast too
    warm = time.time()
    transcribe(np.zeros(RATE, np.float32), False)
    warm = time.time() - warm       # how fast this computer is
    speak = None
    if not args.no_speech:
        try:
            voice = os.environ.get("ELEVENLABS_VOICE")
            if os.environ.get("ELEVENLABS_API_KEY") and voice:
                speak = ElevenSpeech(os.environ["ELEVENLABS_API_KEY"], voice,
                                     os.environ.get("ELEVENLABS_MODEL", "eleven_v4_turbo"),
                                     dict.fromkeys(("hi", "mix"), os.environ.get("ELEVENLABS_VOICE_HINDI") or voice))
            else:
                speak = Speech()
                list(speak("Hi."))        # warm up
        except Exception as e:
            print("Speaker off:", e, flush=True)
    scribe = Scribe(os.environ["ELEVENLABS_API_KEY"], os.environ.get("ELEVENLABS_HEARING", "scribe_v3")) \
        if args.lang == "en" and os.environ.get("ELEVENLABS_API_KEY") else None
    claude = (ClaudeApi if os.environ.get("ANTHROPIC_API_KEY") else ClaudeCli)(args.claude_model)
    board = NetLink(args.listen, bytes.fromhex(key))
    work = Work()
    parts += [board, work]

    def status(s):
        if s != page.state:
            page.state = s
            board.send("S", s)

    live_every = max(LIVE_EVERY, 5 * warm)
    buf, asking, unchecked, last_live = [], False, 0, 0
    drafted, dropped = -RATE, 0     # where the speech of the last draft ended; samples cut off from a long question
    sentence = 0            # number of the sentence being spoken now
    settled = -1            # sentence whose live text stopped changing: it is finished, even if the room is noisy

    def worker():
        nonlocal settled, live_every
        before = (-1, "")
        draft = (-1, 0, "")     # sentence, where its speech ends, text
        awake = Awake()

        skills_told = SKILLS.read()
        language, talked = "en", 0      # talked: when the last conversation ended or will end

        def hear(audio, kind, began):
            """The text of a piece of speech. In Urdu and Hindi nothing leaves this machine before "Hey bro"."""
            nonlocal language
            if language != "en" and time.time() > talked + ENGLISH_AFTER:
                print("Quiet for a while: back to English.", flush=True)
                language = "en"
            if language == "en":
                return transcribe(audio, kind == "question")
            called = ""
            if kind != "question" and began >= awake.until:
                text = transcribe(audio, False)
                rest = after_wake(text)
                if rest is None or not rest and len(audio) < 1.6 * RATE:       # not called, or "Hey bro" alone
                    return text         # (longer: there were words after it that sound like nothing in English)
                called = WAKE_HINT + ", "
            elif kind == "live":        # only the finished sentence is worth sending
                return ""
            try:
                text = scribe(audio, "hi" if language == "mix" else language)
            except (OSError, RuntimeError, ValueError, KeyError, http.client.HTTPException) as e:
                print("ElevenLabs hearing failed, back to English:", e, flush=True)
                name, language = LANGUAGES[language][0], "en"
                for sound in speak(f"I cannot understand {name} right now. Please speak English.") if speak else ():
                    board.send_sound(sound)
                return ""
            if called:
                rest = after_wake(text)
                text = called + (rest if rest is not None else text)
            return text

        def stay_awake(seconds):
            nonlocal talked
            awake.stay(seconds)
            talked = awake.until
            status("Yes?")
            threading.Timer(seconds + 0.1, lambda: time.time() > awake.until and page.state == "Yes?" and status("Listening")).start()

        answer_until = 0        # an answer stays on the OLED until there was time to read it
        while True:
            kind, (audio, number, began, end) = work.get()
            started = time.time()
            try:
                if kind == "question":
                    awake.called()
                    status("Writing...")
                asked = kind in ("said", "question")
                if asked and draft[0] == number and draft[2] and abs(draft[1] - end) < 0.1 * RATE:
                    text, early = draft[2], "early text used"       # nothing was said since the draft
                else:
                    early = ("no early text" if draft[0] != number else "early text empty" if not draft[2] else
                             f"speech ended {(end - draft[1]) / RATE:+.1f}s from early text")
                    text = hear(audio, kind, began)
                wrote = time.time() - started
                if kind == "draft":
                    draft = (number, end, text)
                    if text and number == sentence and not asking:
                        page.live = text
                        if time.time() > answer_until:
                            board.send("L", text)
                    continue
                if kind == "question":
                    text = after_wake(text) or text
                if kind == "live":
                    live_every = max(LIVE_EVERY, 5 * wrote)        # leaves most of the processor free
                    words = "".join(c for c in text.lower() if c.isalnum())
                    if words and (number, words) == before:
                        settled = number
                    before = (number, words)
                    if text and number == sentence:
                        page.live = text
                        if time.time() > answer_until:
                            board.send("L", text)
                    continue
                if kind == "said":
                    page.live = ""
                    question = after_wake(text)
                    if question is None and wake_up_order(text):
                        question = text
                    if question is not None:
                        awake.called()
                    elif awake.follow_up(text, began):
                        question = text
                    elif awake.still_talking(began):
                        stay_awake(Awake.STAY)
                    if question == "":
                        answer_until = 0
                        stay_awake(WAKE_WAIT)
                        board.send("T", "Ask your question.")
                        continue
                    if question is not None:
                        kind, text = "question", question
                if kind == "said":
                    if text:
                        page.add("said", text)
                        if time.time() > answer_until:
                            board.send("T", text)
                elif not text:
                    board.send("T", "I didn't hear anything. Hold BOOT and speak.")
                else:
                    page.add("question", text)
                    board.send("T", text)
                    status("Thinking...")
                    if sleep_order(text):
                        awake.sleep()
                        language = "en"         # the default for the next conversation
                        board.send("T", "Sleeping.")
                        status("Listening")
                        continue
                    order, talk, quiet = head_moves(text, True), 0, True
                    skill = None if order or language_order(text, language) else SKILLS.called(text)
                    if skill:
                        order, quiet = ([skill["word"]] if skill["word"] else [], skill["reply"] or skill["name"].replace("_", " ").capitalize() + "."), not skill["reply"]
                    for i, word in enumerate(order[0] if order else []):
                        if i and order[0] is WAKE_UP_MOVES:
                            time.sleep(WAKE_UP_PAUSE[order[0][i - 1]])
                        board.send("C", word)
                    wanted = language_order(text, language)
                    if wanted and (wanted == "en" or scribe):
                        language = wanted
                        answer = LANGUAGES[language][2]
                    else:
                        if order:
                            answer = order[1]
                        else:
                            if SKILLS.read() is not skills_told:        # a new skill: Claude must hear about it
                                skills_told = SKILLS.read()
                                claude.stop()
                            answer = claude.ask(text + LANGUAGES[language][1])
                        wanted = re.fullmatch(r"\W*SWITCH (ur|hi|en|mix)\W*", answer)
                        if wanted and (wanted[1] == "en" or scribe):
                            language = wanted[1]
                            answer = LANGUAGES[language][2]
                        if not order and (known := re.fullmatch(r"\W*SKILL ([a-z0-9_]+)\W*", answer)):
                            skill = SKILLS.named(known[1])
                            answer = (skill["reply"] or skill["name"].replace("_", " ").capitalize() + ".") if skill else "I do not know that yet."
                            if skill and skill["word"]:
                                board.send("C", skill["word"])
                            if skill and not skill["reply"]:
                                order = [], answer
                    page.add("answer", answer)
                    board.send("T", answer)
                    answer_until = time.time() + (3 if order else 12 + len(answer) / 12)
                    if speak and not (order and quiet):     # the head moves: no need to say it too
                        begin, size = time.time(), 0
                        for sound in speak(answer, language):
                            board.send_sound(sound)
                            size += len(sound)
                        talk = max(0, begin + size / 2 / RATE + 1 - time.time())        # it cannot hear while it speaks
                    stay_awake(talk + Awake.STAY)
                    print(f"   (text {wrote:.1f}s, answer {time.time() - started - wrote:.1f}s, {early})", flush=True)
            except Exception as e:
                awake.sleep()
                page.add("error", str(e))
                board.send("T", "Error: " + str(e)[:100])
                answer_until = time.time() + 5
            if time.time() > awake.until:
                status("Listening")

    threading.Thread(target=worker, daemon=True).start()
    print(f"Ready. Live text: http://127.0.0.1:{WEB_PORT}" +
          f"  Waiting for the board on port {args.listen}.", flush=True)

    def greet():
        page.state = "Listening"
        board.send("S", "Listening")
        board.send("T", 'Say "Hey bro" and ask, or hold BOOT.')

    board.on_connect = greet
    # Skips short noises: "Hey bro" is longer than 0.25 s of clear speech.
    vad = VadOptions(threshold=0.6, min_speech_duration_ms=250, min_silence_duration_ms=300, speech_pad_ms=200)
    try:
        for p in board.packets_in():
            held = bool(p[3] & ASK)
            if held != asking:
                if asking and len(buf) * FRAMES > 0.4 * RATE:       # BOOT released: question is complete
                    audio = np.concatenate(buf)
                    speech = get_speech_timestamps(louder(audio), vad)
                    end = speech[-1]["end"] if speech else len(audio)
                    work.put("question", (audio, sentence, 0, dropped + end))
                elif held and page.live and buf:        # BOOT pressed: keep what was said before it
                    work.put("said", (np.concatenate(buf), sentence, 0, -RATE))
                buf, asking, unchecked, drafted, dropped = [], held, 0, -RATE, 0
                sentence += 1
            buf.append(decode(p))
            if asking:
                extra = len(buf) - 28 * RATE // FRAMES
                if extra > 0:
                    buf, dropped = buf[extra:], dropped + extra * FRAMES
                unchecked += 1
                if unchecked >= 8 and args.lang == "en":        # 4 times a second: a pause may be the end of the question
                    unchecked = 0
                    audio = np.concatenate(buf)
                    speech = get_speech_timestamps(louder(audio), vad)
                    end = speech[-1]["end"] if speech else len(audio)
                    if len(audio) - end > DRAFT_SILENCE * RATE and abs(dropped + end - drafted) > 0.1 * RATE:
                        drafted = dropped + end
                        work.put("draft", (audio, sentence, 0, drafted))
                continue
            unchecked += 1
            if p[3] & END:          # microphone switched off: finish the sentence now
                unchecked = 5
            if unchecked < 5:       # look for speech 6 times a second
                continue
            unchecked = 0
            audio = np.concatenate(buf)
            speech = get_speech_timestamps(louder(audio), vad)
            if not speech:
                buf = buf[-RATE // FRAMES:]     # keep 1 s, so the first word is not cut
                continue
            start, end = speech[0]["start"], speech[-1]["end"]
            if p[3] & END or settled == sentence or len(audio) - end > (END_SILENCE - 0.2) * RATE:    # sentence is complete
                work.put("said", (audio[start:end], sentence, time.time() - (len(audio) - start) / RATE, end))
                buf, drafted = [], -RATE
                sentence += 1
            elif len(audio) > MAX_SPEECH * RATE:    # non-stop talking: cut at the last short pause
                cut = speech[-1]["start"] if len(speech) > 1 else end
                work.put("said", (audio[start:cut], sentence, time.time() - (len(audio) - start) / RATE, cut))
                sentence, drafted = sentence + 1, -RATE
                buf = buf[cut // FRAMES:] if len(speech) > 1 else []
            elif len(audio) - end > DRAFT_SILENCE * RATE and abs(end - drafted) > 0.1 * RATE:
                drafted, last_live = end, time.time()
                work.put("draft", (audio[start:end], sentence, time.time() - (len(audio) - start) / RATE, end))
            elif work.idle and time.time() - last_live > live_every and end - start > 0.6 * RATE:
                last_live = time.time()
                work.put("live", (audio[start:end], sentence, time.time() - (len(audio) - start) / RATE, end))
    finally:
        claude.stop()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped.", flush=True)
        os._exit(0)     # skip waiting for the background threads
