// The vision service: an OpenAI-compatible server on the network with a model that sees images (Ollama with
// qwen2.5vl or llava, LM Studio, llama.cpp's server, OmniRoute, or a cloud API), set in VISION_CONFIG. The console's
// own models read text only, so an image attached in the chat or sent to the API is described by that model and the
// description is what Garlic's model reads (attach.c).
#ifndef CHAT_VISION_H
#define CHAT_VISION_H

#include <stddef.h>

#include "api_proto.h"
#include "paths.h"

#define VISION_CONFIG GARLIC_DIR "/vision.json"

typedef struct {
    char url[512];      // the chat.completions URL (a base URL ending in /v1 gets /chat/completions added)
    char model[128];
    char key[256];      // its API key, "" for none
    char prompt[1024];  // what the vision model is asked
    int max_tokens;
} VisionConfig;

extern VisionConfig vision_cfg;
extern int vision_ready;   // a configuration with a URL was read

// Reads the configuration (JSON text). Returns 0, or -1 with the reason in err.
int vision_load(const char* json, size_t n, char* err, size_t errn);
// attach.h's AttachVision: describes the image at url (a data: URL or an http(s) URL).
int vision_describe(const char* url, size_t n, const char* name, Sb* out);
// The request's body for an image (tests read it)
void vision_body(const char* url, size_t n, Sb* body);

#endif
