// Settings > Tools and Settings > Updates (main.c includes this after settings.inc and lite.inc). English only for
// now: their rows are plain strings, not ui_strings.inc's.

static void tools_page(void) {
    int focus = 0;
    while (!set_exit) {
        static char srv[MCP_MAX_SERVERS][96], srv_v[MCP_MAX_SERVERS][220], vis[300], conn[64];
        SetRow rows[MCP_MAX_SERVERS + 8];
        int n = 0;
        rows[n++] = (SetRow){"Use MCP tools in the chat", "The model may call the tools of your MCP servers", NULL,
                             SR_SWITCH, mcp_enabled};
        int r_connect = n;
        snprintf(conn, sizeof(conn), "%s", tools_state == 1 ? "connecting..." : "");
        rows[n++] = (SetRow){"Connect again", "Reads " MCP_CONFIG " and " VISION_CONFIG " again", conn[0] ? conn : NULL,
                             SR_ACTION, 0};
        int r_srv0 = n;
        for (int i = 0; i < mcp_n_servers && i < MCP_MAX_SERVERS; i++) {
            McpServer* m = &mcp_servers[i];
            snprintf(srv[i], sizeof(srv[i]), "MCP: %s", m->name);
            if (m->ok) snprintf(srv_v[i], sizeof(srv_v[i]), "%d tools", m->n_tools);
            else if (!m->enabled && !m->error[0]) snprintf(srv_v[i], sizeof(srv_v[i]), "off");
            else snprintf(srv_v[i], sizeof(srv_v[i]), "%s", m->error[0] ? m->error : "not connected");
            rows[n++] = (SetRow){srv[i], m->url, srv_v[i], SR_INFO, 0};
        }
        (void)r_srv0;
        if (vision_ready) snprintf(vis, sizeof(vis), "%s (%s)", vision_cfg.url, vision_cfg.model[0] ? vision_cfg.model : "default model");
        else snprintf(vis, sizeof(vis), "not set up: images cannot be seen");
        rows[n++] = (SetRow){"Vision service", "Describes images for the model (" VISION_CONFIG ")", vis, SR_INFO, 0};
        int r_https = n;
        rows[n++] = (SetRow){"Check HTTPS certificates", "Turn off only if a server's certificate is too new for the console",
                             NULL, SR_SWITCH, !http_insecure};
        const char* note = tools_note[0] ? tools_note : NULL;
        int k = page_run(tr(S_SETTINGS), "Tools", rows, n, &focus, note);
        if (k < 0) return;
        if (k == 0) {
            mcp_enabled = !mcp_enabled;
            tools_settings_save();

            say("settings: MCP tools %s", mcp_enabled ? "on" : "off");
        } else if (k == r_connect) {
            if (tools_state == 1) continue;   // (the start-up thread is still at it)
            draw_download(-1, "Connecting", "Connecting to the MCP servers...", NULL, NULL);
            present();
            tools_vision_load();
            scePthreadMutexLock(&tools_mu);
            tools_state = 1;
            tools_connect();
            tools_state = 2;
            scePthreadMutexUnlock(&tools_mu);

        } else if (k == r_https) {
            http_insecure = !http_insecure;
            tools_settings_save();
        }
    }
}

static void update_page(void) {
    int focus = 0;
    while (!set_exit) {
        static char latest[96];
        SetRow rows[6];
        int n = 0;
        rows[n++] = (SetRow){"This version", GARLIC_REPO, GARLIC_VERSION, SR_INFO, 0};
        if (upd_state == 1) snprintf(latest, sizeof(latest), "checking...");
        else if (upd_state == 3) snprintf(latest, sizeof(latest), "%s", upd_err);
        else if (upd_state == 2) snprintf(latest, sizeof(latest), "%s%s", upd_tag[0] ? upd_tag : "none",
                                          upd_newer ? " (newer)" : upd_url[0] ? " (you have it)" : "");
        else snprintf(latest, sizeof(latest), "not checked");
        rows[n++] = (SetRow){"Latest release", NULL, latest, SR_INFO, 0};
        int r_check = n;
        rows[n++] = (SetRow){"Check now", NULL, NULL, SR_ACTION, 0};
        int r_install = -1;
        if (upd_state == 2 && upd_url[0]) {
            r_install = n;
            rows[n++] = (SetRow){upd_newer ? "Download and install" : "Install this version again",
                                 "The app only: the models stay as they are", NULL, SR_ACTION, 0};
        }
        int r_start = n;
        rows[n++] = (SetRow){"Check at start-up", "A note in the chat when there is a new version", NULL, SR_SWITCH,
                             upd_at_start};
        int k = page_run(tr(S_SETTINGS), "Updates", rows, n, &focus, NULL);
        if (k < 0) return;
        if (k == r_check) {
            if (upd_state == 1) continue;
            draw_download(-1, "Updates", "Asking GitHub for the latest release...", NULL, NULL);
            present();
            update_check();
        } else if (k == r_install) {
            update_install();
        } else if (k == r_start) {
            upd_at_start = !upd_at_start;
            mkdir("/data/garlic", 0777);
            int f = open(UPDATE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (f >= 0) {
                const char* v = upd_at_start ? "check 1\n" : "check 0\n";
                if (write(f, v, 8) != 8) say("settings: %s not written", UPDATE_FILE);
                close(f);
            }
        }
    }
}
