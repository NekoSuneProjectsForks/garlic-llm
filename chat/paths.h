// Where this fork keeps its files on the console: the models the lite packages download, and the configuration of
// the tools, the vision service and the updates. (The original app's own files stay where they were: /data/garlic_*,
// the logs, and other models in /data/garlic/models.)
#ifndef CHAT_PATHS_H
#define CHAT_PATHS_H

#define GARLIC_DIR "/data/GarlicLLM"
#define GARLIC_MODELS GARLIC_DIR "/models"   // the weights (the engine also looks in /app0/models and, as before, /data)
#define GARLIC_DOWNLOAD GARLIC_DIR "/Download"   // incomplete downloads and verification; ready models move to models/

#endif
