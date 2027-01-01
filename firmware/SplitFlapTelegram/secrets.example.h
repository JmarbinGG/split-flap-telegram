// Template for secrets.h
// 1. Copy this file to secrets.h in the same folder.
// 2. Fill in your values.
// secrets.h is in .gitignore, so your real values never get committed.
// WiFi is not set here: the board makes a setup WiFi and you pick your network from your phone.

#pragma once

// From @BotFather on Telegram
const char* BOT_TOKEN = "YOUR_BOT_TOKEN";

// Chat IDs allowed to send messages (get yours from @userinfobot).
// The first one also gets the "online" message.
const char* ALLOWED_CHATS[] = { "YOUR_CHAT_ID", "SECOND_CHAT_ID" };

// The WiFi the board makes for setup, and its password (8 or more characters)
const char* SETUP_AP_NAME = "SplitFlap-Setup";
const char* SETUP_AP_PASSWORD = "CHANGE_ME_8_CHARS";

// Settings page password (the user name is "flap"). Empty = no login.
const char* SETTINGS_PASSWORD = "";
