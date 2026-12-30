#!/bin/sh
# Installs or updates the voice server:  voice/deploy.sh user@your-server
# Needs on the server: Docker with the compose plugin, 2 GB memory, 2 CPU cores, 4 GB free disk.
# Needs here: voice/.env with CLAUDE_CODE_OAUTH_TOKEN=... (or ANTHROPIC_API_KEY=...)  (VOICE_KEY is created for you)
set -eu
[ $# -eq 1 ] || { echo "Usage: voice/deploy.sh user@your-server"; exit 1; }
cd "$(dirname "$0")"
umask 077
touch .env
grep -q '^VOICE_KEY=' .env || echo "VOICE_KEY=$(openssl rand -hex 32)" >> .env
grep -Eq '^(CLAUDE_CODE_OAUTH_TOKEN|ANTHROPIC_API_KEY)=.' .env || {
  echo "Run 'claude setup-token' in a terminal, then add the token to voice/.env:"
  echo "CLAUDE_CODE_OAUTH_TOKEN=your-token"
  echo "(Or use an API key from https://platform.claude.com: ANTHROPIC_API_KEY=your-key)"
  exit 1
}
ssh "$1" 'docker compose version >/dev/null 2>&1' || { echo "Cannot use Docker on $1. Install Docker there first, or check the login."; exit 1; }
ssh "$1" 'mkdir -p ~/voice-assistant && chmod 700 ~/voice-assistant'
scp -p .env .dockerignore Dockerfile compose.yaml requirements.txt assistant.py page.html persona.md skills.json "$1:voice-assistant/"
ssh "$1" 'cd ~/voice-assistant && docker compose up -d --build && echo "Loading the speech model (first time: a few minutes)..." &&
  for i in $(seq 120); do docker compose logs --since 30m voice 2>&1 | grep -q "Ready." && echo "Server is ready." && exit 0; sleep 5; done
  echo "Not ready yet. Last messages:"; docker compose logs --tail 20 voice; exit 1'
echo "Allow incoming TCP port 8770 in the server's firewall, then set the board:  make voice-pair SERVER=<server address>"
