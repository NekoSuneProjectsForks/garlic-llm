// Attachments: files and images given to the model, by the API (a message's content parts: "file", "input_file",
// "image_url", "input_image") or picked on the console (Touchpad on the chat screen). Text files of any kind (code,
// logs, JSON, CSV, Markdown...) go to the model as their text, PDF and Word (.docx) files as the text taken out of
// them, and images as a description that the vision service writes (vision.c), since the console's models read text
// only. Each one is wrapped in <file name="..."> ... </file> so the model knows where it begins and ends.
// No console calls here: tests/attach_test.c runs it on a PC.
#ifndef CHAT_ATTACH_H
#define CHAT_ATTACH_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"

#define ATTACH_TEXT_MAX (768 << 10)   // the most text one attachment gives the model (the rest is cut, and says so)

// What an image becomes: the description by the vision service of an image given as a data: URL (data, n bytes) or an
// http(s) URL. Writes it to out and returns 0, or -1 with the reason in out. NULL: no vision service.
typedef int (*AttachVision)(const char* url, size_t n, const char* name, Sb* out);
extern AttachVision attach_vision;

// Kind of a file, by its first bytes (and its name when they do not say)
enum { ATT_TEXT, ATT_IMAGE, ATT_PDF, ATT_DOCX, ATT_BINARY };
int attach_kind(const char* name, const uint8_t* p, size_t n);
const char* attach_image_mime(const uint8_t* p, size_t n);   // "image/png", ... or NULL

// A file's bytes for the model, wrapped as an attachment, appended to out. Returns its kind.
int attach_file(const char* name, const uint8_t* p, size_t n, Sb* out);
// Text appended with the model's tool tags broken (a word joiner after the '<') and cut at ATTACH_TEXT_MAX
void attach_safe_text(Sb* out, const char* p, size_t n);
// An image URL (data: or http(s)) for the model, appended to out.
void attach_image_url(const char* name, const char* url, size_t n, Sb* out);

// One content part of an API message that is not plain text: appended to out. Returns 0, or -1 if the part is not
// one the API knows (it is then left out). Installed into api_proto.c by attach_install.
int attach_part(const JNode* pool, int part, Sb* out);
void attach_install(void);

// Base64 (standard or URL alphabet, spaces skipped): decoded bytes into out (n bytes), or -1. b64_encode appends.
int b64_decode(const char* s, size_t n, uint8_t** out, size_t* out_n);
void b64_encode(const uint8_t* p, size_t n, Sb* out);

// The text in a PDF (its text operators, after inflating its streams) or a .docx (its paragraphs), appended to out.
// Returns 0, or -1 if none could be found.
int attach_pdf_text(const uint8_t* p, size_t n, Sb* out);
int attach_docx_text(const uint8_t* p, size_t n, Sb* out);

#endif
