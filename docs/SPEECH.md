# Speech Creator — ElevenLabs & Local OmniVoice Tutorial

Give your NPCs, bosses, and cutscenes real spoken voices without recording
anything. Open the **Speech** pane in the IDE (activity bar **Speech** icon,
or the command palette entry *Pane: Speech Creator*), paste your own
**ElevenLabs API key**, write a line of dialogue, pick a voice, and generate.
The line saves as a native MP3 inside your project, ready to attach in the
Dialogue editor — and it ships in the native export like any other media.

## Your API key stays in the IDE

The key is entered in the pane itself and stored only in the IDE's local
storage — the same rule as the AI Coding Agent key. It is sent to
ElevenLabs only when you load voices or generate speech. It is **never**
written into project files, never committed to git, and never baked into
the exported game. The exported game needs no key at all: it just plays the
MP3 files you generated.

Get a key at [elevenlabs.io](https://elevenlabs.io) → your profile → **API
Keys**. Paste it into the masked **API key** field and click **Save key
locally**. The badge next to the pane title switches to *ElevenLabs
connected* when a key is present.

## Step by step

1. **Paste your ElevenLabs API key** and save it locally.
2. **Load my voices** (optional) — fetches your own ElevenLabs voice library
   (cloned and library voices) into the voice dropdown, below the built-in
   presets. You can also pick **Custom voice id…** and paste any voice id
   from your ElevenLabs library.
3. **Pick a model** — Multilingual v2 (best quality, 29 languages) by
   default; Flash v2.5 is cheapest; Turbo v2.5 is fast; Eleven v3 is the
   newest expressive model.
4. **Tune the voice settings** — stability (0–1, steadier delivery),
   similarity boost (0–1, closer to the original voice), style
   exaggeration (0–1), speed (0.5–2.0×), and speaker boost. Values are
   clamped to the ranges the ElevenLabs API accepts.
5. **Write the line** in the prompt box. The quick-prompt buttons
   (Guard / Quest giver / Boss / Merchant) drop in example lines you can
   rewrite.
6. **Generate speech.** The MP3 saves to `assets/audio/voice/<line>.mp3`
   (the file name defaults from your line text; you can set your own file
   name or a full output path ending in `.mp3`). It plays back right in the
   pane, and appears in the saved-speech list.

Generation uses your ElevenLabs plan's characters/quota — longer lines cost
more characters. The pane reports the character count and file size after
each generation.

## Attaching speech to dialogue

Generated files land in `assets/audio/voice/`, which the Dialogue &
Quest editor already scans: open the **Triggers** pane, select a dialogue
node or choice, and pick the MP3 in its **Sound** dropdown. The line then
plays its voice in the game (with your typewriter speed, text colour, and
font size styling), and the same sound plays in the dialogue preview.

Cutscene subtitle lines can reference the same files.

## Export

Speech MP3s are native media: tick the **Media** system (or **Assets**) in
the export chooser and they ship beside the exe with your other MP4/MP3/WAV
files. No HTML, no web assets, no API key in the package — the game only
ever plays the audio files.

## Troubleshooting

- **"Paste your ElevenLabs API key…"** — the pane has no key yet. Paste it
  and click **Save key locally** (or just generate — saving is automatic).
- **HTTP 401 / unauthorized** — the key is wrong, expired, or copied with
  extra spaces. Re-copy it from ElevenLabs → Profile → API Keys.
- **HTTP 422 / voice not found** — the voice id doesn't exist on your
  account. Click **Load my voices** and pick from your library instead.
- **Quota errors** — your ElevenLabs plan's character allowance is used up;
  switch to Flash v2.5 for cheaper generation or top up your plan.
- **Line doesn't appear in Dialogue Sound dropdown** — click **Refresh
  saved speech** in this pane, then reopen the Dialogue editor's sound
  list; files must be `.mp3`/`.wav`/`.ogg` inside the project.
- **Nothing happens on Generate** — the editor needs `curl` installed (it
  ships with Windows 10+ and macOS; on Linux install the `curl` package).
  The status line shows the exact error if the call fails.

## Local OmniVoice — free voices on your own PC (no API key)

Besides ElevenLabs, the Speech pane can generate with **OmniVoice running
locally on your own machine** — a free, open-source text-to-speech model
(600+ languages) that you install and start yourself. Click **Local
OmniVoice (your PC)** at the top of the pane.

> **It's danger for your CPU / GPU**

Local generation runs a full AI speech model on your own hardware. It can
use a lot of CPU/GPU, heat up your laptop, and be slow on weaker machines —
the pane shows this warning first and waits for you to click **I understand
— continue** before the local controls unlock. (The acknowledgement is
remembered, so you only confirm once.)

### Set it up yourself

In a terminal (PowerShell/Terminal on Windows, Terminal on macOS/Linux):

```bash
pip install omnivoice
```

```bash
omnivoice-demo --share
```

Step 1 installs the OmniVoice package (plus PyTorch, which it depends on —
the first install is large and can take a while). Step 2 loads the model
and starts the demo; leave that window open while you generate. The demo
prints a local address — by default `http://127.0.0.1:7860` — and, because
of `--share`, also a public `https://….gradio.live` link. Paste either one
into **Demo address** in the pane and click **Check connection**. The local
address is safer: the public link exposes your demo to anyone who has it.

### Generate locally

1. Click **Local OmniVoice (your PC)** and acknowledge the CPU/GPU warning.
2. Confirm **Check connection** says *Local demo connected*.
3. Design a voice with the **Voice Design** dropdowns (Gender, Age, Pitch,
   Style, English accent, Chinese dialect — or leave them on *Auto*), or
   leave everything on Auto for a random voice.
4. Tune **inference steps** (lower = faster, 32 is the quality default),
   **guidance scale**, **speed** (or a fixed **duration**), and the
   denoise/preprocess/postprocess checkboxes.
5. Write the line (inline tags like `[laughter]` work) and click
   **Generate speech (Local OmniVoice)**.

The IDE talks to your demo over its local queue API and saves the result as
a native WAV in `assets/audio/voice/<line>.wav` — same folder as ElevenLabs
lines, so it appears in the Dialogue editor's Sound dropdown and ships in
the native export. The model itself only ever runs in your own demo
process; nothing about OmniVoice is inside the IDE or the exported game.

### Local troubleshooting

- **"Could not reach the local OmniVoice demo…"** — the demo isn't running
  (or crashed). Re-run `omnivoice-demo --share`, wait for *Model loaded*,
  and check the address again. First start downloads the model and can take
  several minutes on CPU.
- **Generation is very slow** — expected on CPU-only machines: it's danger
  for your CPU / GPU. Lower **inference steps** (e.g. 16) for faster drafts,
  or use a GPU if you have one. Keep lines short while drafting.
- **"no Voice Design endpoint"** — the address points at something else.
  Use the address printed by `omnivoice-demo` itself.
- **Fan noise / heat** — stop the demo with Ctrl+C in its window when
  you're done generating; the model keeps using GPU memory while it runs.
