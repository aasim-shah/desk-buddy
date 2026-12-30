FROM python:3.13-slim
RUN apt-get update && apt-get install -y --no-install-recommends curl ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt
RUN useradd -m app && mkdir /models && chown app /models
USER app
# Claude Code: answers questions when .env has CLAUDE_CODE_OAUTH_TOKEN instead of an API key
RUN curl -fsSL https://claude.ai/install.sh -o /tmp/install.sh && bash /tmp/install.sh && rm /tmp/install.sh && /home/app/.local/bin/claude --version
ENV HF_HOME=/models VOICE_MODELS=/models PYTHONUNBUFFERED=1 PATH=/home/app/.local/bin:$PATH DISABLE_AUTOUPDATER=1
COPY assistant.py page.html persona.md skills.json ./
CMD ["sh", "-c", "exec python assistant.py --listen 8770 --web-host 0.0.0.0 --quiet --model ${WHISPER_MODEL:-small} --lang ${VOICE_LANG:-en} --claude-model ${CLAUDE_MODEL:-haiku}"]
