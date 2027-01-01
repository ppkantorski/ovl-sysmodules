#include "gui_main.hpp"
#if defined(__SWITCH2__)
#include <module_funcs.hpp>
#include <cstring>
#include <strings.h>
#endif

constexpr const char* const amsContentsPath = "/atmosphere/contents";
constexpr const char* const boot2FlagFormat = "/atmosphere/contents/%016lX/flags/boot2.flag";
constexpr const char* const boot2FlagFolder = "/atmosphere/contents/%016lX/flags";

#if !defined(__SWITCH2__)
static char pathBuffer[FS_MAX_PATH];
#endif

// Value text: the auto-start glyph, the divider, then On / Off in Ultrahand's language
static std::string statusText(bool running, bool autoStart) {
    std::string text = autoStart ? "" : "";
    text += running ? ult::ON : ult::OFF;
    return text;
}

// Text in the user's language, from /config/sys-modules/lang/<lang>.json (the key
// itself when it has no translation). Looked up once, when the list is built.
static std::string tr(const std::string& key) {
    std::shared_lock<std::shared_mutex> lock(tsl::gfx::s_translationCacheMutex);
    const auto it = ult::translationCache.find(key);
    return it != ult::translationCache.end() ? it->second : key;
}

// Largest font size, up to maxSize, at which text fits in maxWidth
static u32 fitFontSize(tsl::gfx::Renderer* renderer, const std::string& text, u32 maxSize, s32 maxWidth) {
    u32 size = maxSize;
    while (size > 10 && static_cast<s32>(renderer->getTextDimensions(text, false, size).first) > maxWidth)
        --size;
    return size;
}

// A hint line under a section header. Both sections' hints use one size (the largest,
// up to 15, at which both fit); it only shrinks for a long translation. They may run up to the footer margin, as the English did.
static tsl::elm::CustomDrawer* hintLine(const std::string& text) {
    return new tsl::elm::CustomDrawer([line = "  " + tr(text)](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
        static u32 size = 0;
        if (!size) {
            const s32 maxWidth = static_cast<s32>(tsl::cfg::FramebufferWidth) - 30 - (x + 5);
            size = std::min(
                fitFontSize(renderer, "  " + tr("These sysmodules can be toggled at any time."), 15, maxWidth),
                fitFontSize(renderer, "  " + tr("These sysmodules need a reboot to work."), 15, maxWidth));
        }
        renderer->drawString(line, false, x + 5, y + 13, size, tsl::warningTextColor);
    });
}

// Pre-allocate buffer for file reading to avoid repeated allocations
#if !defined(__SWITCH2__)   // (toolbox.json, Switch 1 only)
static char fileBuffer[4096];
#endif

#if !defined(__SWITCH2__)   // (Switch 2: ult::module::stop asks the plugin to close)
// ----------------------------------------------------------------------------
// tryGracefulShutdown
//
// Sends the declared void->void IPC command to the module, then polls pmdmnt
// waiting for the process to unload. Returns true only if the process actually
// exited. Returns false if the service is not registered, the dispatch fails,
// or the process is still alive after the polling window.
//
// The IPC dispatch itself is a synchronous kernel round-trip — it returns as
// soon as the handler replies (typically setting gRunning=false and returning).
// The polling window covers the small gap between the handler replying and the
// process fully unloading from the kernel's process table. 200 ms is a very
// conservative ceiling; a well-behaved module exits within the first poll.
//
// shutdown_service is asked of sm (smGetServiceOriginal, no libnx overrides). sm
// holds a request for a name that isn't registered until it is, so the module must
// have registered it by then. shutdown_port (a named kernel port, e.g. sys-tune's
// "tune") is connected to directly, and fails at once when the port isn't there.
//
// failRc (optional): why it failed. The connect's or the command's result, or 0 when
// the process was still there after the polling window.
// ----------------------------------------------------------------------------
static bool tryGracefulShutdown(const SystemModule& module, Result* failRc = nullptr) {
    if (failRc) *failRc = 0;
    if (!module.hasGracefulShutdown)
        return false;

    // smGetServiceOriginal takes a raw Handle*, not a Service*. Wrap it after.
    // A named kernel port (shutdown_port) is never asked of sm: sm holds a request for a
    // name it doesn't have until that name is registered, so it would never return.
    // svcConnectToNamedPort returns at once when the port is not there (yet).
    Handle handle = INVALID_HANDLE;
    Result rc = module.gracefulShutdownIsPort
              ? svcConnectToNamedPort(&handle, module.gracefulShutdownService)
              : smGetServiceOriginal(&handle, smEncodeName(module.gracefulShutdownService));
    if (R_FAILED(rc)) {
        if (failRc) *failRc = rc;
        return false; // Service not registered — fork mismatch or module not ready.
    }
    Service srv = {};
    serviceCreate(&srv, handle);

    rc = serviceDispatch(&srv, module.gracefulShutdownCmd);
    serviceClose(&srv);
    if (R_FAILED(rc)) {
        if (failRc) *failRc = rc;
        return false; // Module rejected the command or dispatcher error.
    }

    // Poll for process exit. The handler has already replied; we are waiting
    // for the module's main loop to observe gRunning=false and fully unload.
    // 200 ms hard ceiling — 4 polls of 50 ms. Any well-behaved module exits
    // within the first interval; a misbehaving one causes a bounded UI pause.
    constexpr u64 pollIntervalNs = 50'000'000ULL;  // 50 ms
    constexpr u64 timeoutNs      = 200'000'000ULL; // 200 ms hard ceiling
    u64 elapsedNs = 0;
    while (elapsedNs < timeoutNs) {
        u64 pid = 0;
        if (R_FAILED(pmdmntGetProcessId(&pid, module.programId)) || pid == 0)
            return true; // Process is gone — graceful exit confirmed.
        svcSleepThread(pollIntervalNs);
        elapsedNs += pollIntervalNs;
    }
    return false; // Process still alive after 200 ms — treat as failure.
}
#endif

#if defined(__SWITCH2__)
// ----------------------------------------------------------------------------
// Switch 2: kaiHEN plugins
//
// A sysmodule is a kaiHEN plugin in its own folder, /kaihen/plugins/<name>/<name>.nso, named
// by that folder, and started and stopped through HEN's homebrew session (libultrahand's
// ult::module): every plugin shares HEN's program ID, so pm can't tell them apart or end
// one alone.
//
// Y, as boot2.flag on Switch 1: whether kaiHEN starts it at boot. Off is the plugin folder's
// flags/manual.flag (ult::module::setAutoStart), so an update that replaces toolbox.json keeps it.
// Its optional toolbox.json (read by ult::module as kaiHEN reads it) gives:
//   - requires_reboot: a static module, listed under Static, which A does not start or stop;
//   - load_priority: the order of each section, as kaiHEN starts them (ties by name).
// A plugin left in /kaihen/plugins itself is moved into its folder first
// (ult::module::moveIntoFolder), as kaiHEN does at boot.
//
// The version: read from the plugin's file by ult::module::version, once, when the list is
// first built. First the version field of its header (the module name block at the start of
// its read-only data, followed by {"NXVR", length, version}: sys-tune's and nx-ovlloader's
// Switch 2 builds have one), else a "<name> v<version>" line in that data.
// ----------------------------------------------------------------------------
constexpr const char* const kaihenPluginsPath = "/kaihen/plugins";

// Neither listed nor moved: Ultrahand's own loader (stopping it would end this overlay, as
// Tesla's loader is left out on Switch 1) and LayeredFS, which is part of HEN
static bool isHiddenPlugin(const char* name) {
    return strcasecmp(name, "nx-ovlloader") == 0 || strcasecmp(name, "layeredfs") == 0;
}

void GuiMain::openThreadEntry(void*) {
    s_openActive = ult::module::activeStates(s_openNames);   // (one HEN session)
}

// The states from openThreadEntry, by plugin name (false when it didn't run)
bool GuiMain::takeOpenStates(std::unordered_map<std::string, bool>& out) {
    if (!s_openLive)
        return false;
    threadWaitForExit(&s_openThread);
    threadClose(&s_openThread);
    s_openLive = false;
    for (size_t i = 0; i < s_openNames.size() && i < s_openActive.size(); ++i)
        out[s_openNames[i]] = s_openActive[i];
    return true;
}

// The plugin folders, once per overlay session (see above)
void GuiMain::scanModules() {
    s_scanTried = true;
    s_modules.reserve(16);

    // Loose plugins first: the names are collected before anything is moved, so the folder is
    // never changed while it is read
    if (DIR* dir = opendir(kaihenPluginsPath)) {
        std::vector<std::string> loose;
        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) {
            if (entry->d_name[0] == '.' || entry->d_type == DT_DIR)
                continue;
            const size_t length = std::strlen(entry->d_name);
            if (length <= 4 || strcasecmp(entry->d_name + length - 4, ".nso") != 0)
                continue;
            std::string name(entry->d_name, length - 4);
            if (!isHiddenPlugin(name.c_str()))
                loose.push_back(std::move(name));
        }
        closedir(dir);
        for (const auto& name : loose)
            (void)ult::module::moveIntoFolder(name);
    }

    DIR* dir = opendir(kaihenPluginsPath);
    if (dir) {
        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr) {
            // Hidden entries (macOS's "._" files, .DS_Store) and __MACOSX are never plugins
            if (entry->d_name[0] == '.' || entry->d_type != DT_DIR ||
                strcasecmp(entry->d_name, "__MACOSX") == 0 || isHiddenPlugin(entry->d_name))
                continue;
            std::string name(entry->d_name);
            // A folder without its .nso is not a plugin (kaiHEN does not start it)
            if (!ult::isFile(std::string("sdmc:") + kaihenPluginsPath + "/" + name + "/" + name + ".nso"))
                continue;
            // flags/hide.flag in its folder: not listed
            if (ult::isFile(std::string("sdmc:") + kaihenPluginsPath + "/" + name + "/flags/hide.flag"))
                continue;

            const ult::module::Settings plugin = ult::module::settings(name);
            SystemModule module{};
            module.listItem     = nullptr;   // made in the constructor
            module.programId    = std::hash<std::string>{}(name) | 1;   // (a key: plugins share HEN's ID)
            module.needReboot   = plugin.requiresReboot;
            module.loadPriority = plugin.loadPriority;
            module.displayName  = name;
            module.titleIdStr   = name;      // (no title IDs on Switch 2: MINUS does nothing)
            module.pluginName   = std::move(name);
            s_flagCache[module.programId] = plugin.autoStart;
            s_modules.push_back(std::move(module));
        }
        closedir(dir);
    }

    // HEN's running states on a thread while the versions are read here (createUI takes them)
    s_openNames.clear();
    for (const auto& module : s_modules)
        s_openNames.push_back(module.pluginName);
    s_openActive.clear();
    if (!s_openNames.empty() &&
        R_SUCCEEDED(pluginThreadCreate(&s_openThread, openThreadEntry, nullptr, nullptr, 0x8000, 0x2C))) {
        if (R_SUCCEEDED(threadStart(&s_openThread)))
            s_openLive = true;
        else
            threadClose(&s_openThread);
    }

    for (auto& module : s_modules) {
        module.version = ult::module::version(module.pluginName);   // (see above)
        if (!module.version.empty() && (module.version[0] == 'v' || module.version[0] == 'V'))
            module.version.erase(0, 1);   // ("v2.0.4" shown as 2.0.4; "2.1.0+r4" as it is)
    }

    // As kaiHEN starts them: load priority, then name (case ignored)
    std::sort(s_modules.begin(), s_modules.end(),
        [](const SystemModule &a, const SystemModule &b) {
            ult::module::Settings as, bs;
            as.loadPriority = a.loadPriority;
            bs.loadPriority = b.loadPriority;
            return ult::module::startsBefore(a.pluginName, as, b.pluginName, bs);
        });

    s_scanned = true;
}
#else
// The contents folder is scanned once per overlay session.
void GuiMain::scanModules() {
    s_scanTried = true;
    s_modules.reserve(32);
    
    DIR* dir = opendir(amsContentsPath);
    if (!dir)
        return;

    SystemModule module;
    std::string listItemText;

    struct dirent* entry;
    /* Iterate over contents folder. */
    while ((entry = readdir(dir)) != nullptr) {
        // Skip . and .. entries
        if (entry->d_name[0] == '.')
            continue;

        // Only process directories
        if (entry->d_type != DT_DIR)
            continue;

        // Fast path filtering using pointer comparison
        if (*(uint32_t*)entry->d_name == *(uint32_t*)&"0100" && *(uint64_t*)(&entry->d_name[4]) != *(uint64_t*)&"00000000")
            continue;

        // flags/hide.flag in its folder: not listed (checked before toolbox.json is read)
        std::snprintf(pathBuffer, FS_MAX_PATH, "/atmosphere/contents/%s/flags/hide.flag", entry->d_name);
        if (struct stat st; stat(pathBuffer, &st) == 0)
            continue;

        // Build toolbox.json path
        std::snprintf(pathBuffer, FS_MAX_PATH, "/atmosphere/contents/%s/toolbox.json", entry->d_name);
        
        // Use FILE* for file reading
        FILE* fp = std::fopen(pathBuffer, "rb");
        if (!fp)
            continue;

        // Get file size
        std::fseek(fp, 0, SEEK_END);
        const long size = std::ftell(fp);
        if (size <= 0 || size > 4096) { // Sanity check
            std::fclose(fp);
            continue;
        }
        std::fseek(fp, 0, SEEK_SET);

        // Read directly into static buffer - no allocation
        const size_t bytesRead = std::fread(fileBuffer, 1, size, fp);
        std::fclose(fp);
        
        if (bytesRead != static_cast<size_t>(size))
            continue;

        // Null-terminate for cJSON
        fileBuffer[size] = '\0';

        // Parse JSON using cJSON - parse directly from static buffer
        cJSON* toolboxFileContent = cJSON_ParseWithLength(fileBuffer, size);
        if (!toolboxFileContent)
            continue;

        // Get tid field
        cJSON* tidItem = cJSON_GetObjectItem(toolboxFileContent, "tid");
        if (!tidItem || !cJSON_IsString(tidItem)) {
            cJSON_Delete(toolboxFileContent);
            continue;
        }

        const u64 sysmoduleProgramId = std::strtoul(tidItem->valuestring, nullptr, 16);

        /* Let's not allow Tesla to be killed with this. */
        if (sysmoduleProgramId == 0x420000000007E51AULL) {
            cJSON_Delete(toolboxFileContent);
            continue;
        }

        // Get name field
        cJSON* nameItem = cJSON_GetObjectItem(toolboxFileContent, "name");
        if (!nameItem || !cJSON_IsString(nameItem)) {
            cJSON_Delete(toolboxFileContent);
            continue;
        }

        // Get requires_reboot field
        cJSON* rebootItem = cJSON_GetObjectItem(toolboxFileContent, "requires_reboot");
        if (!rebootItem || !cJSON_IsBool(rebootItem)) {
            cJSON_Delete(toolboxFileContent);
            continue;
        }

        // Build list item text efficiently - assign directly without clearing
        listItemText.assign(nameItem->valuestring);
        
        cJSON* versionItem = cJSON_GetObjectItem(toolboxFileContent, "version");
        const char* versionText = (versionItem && cJSON_IsString(versionItem)) ? versionItem->valuestring : "";

        // -------------------------------------------------------------------
        // Optional graceful-shutdown contract.
        //
        // Sysmodules that own kernel-level state (PCV table mods, hardware
        // overrides, etc.) may declare an IPC endpoint that ovlSysmodules
        // calls before terminating them, giving the module a chance to
        // restore that state cleanly. The contract is fully opt-in.
        //
        // shutdown_service and shutdown_cmd are both required.
        // shutdown_timeout_ms is ignored if present — polling window is hardcoded.
        //
        // For dynamic modules (requires_reboot: false):
        //   Graceful shutdown is attempted first; pmshellTerminateProgram is
        //   the fallback if it fails or times out.
        //
        // For static modules (requires_reboot: true) WITH this contract:
        //   Graceful shutdown is attempted but force-kill is NEVER used as a
        //   fallback. If the graceful call fails the toggle simply does nothing
        //   — state is unchanged. This protects users on older ovl-sysmodules
        //   builds that cannot safely hard-kill the module. These modules are
        //   shown in the Dynamic section so they can be interacted with, but
        //   starting them via the overlay is not supported (needs a reboot).
        //
        // For static modules WITHOUT this contract:
        //   Unchanged — shown in the Static section, not interactable.
        // -------------------------------------------------------------------
        bool gracefulOk = false;
        bool gracefulPort = false;
        char gracefulSvc[16] = {};
        u32  gracefulCmd = 0;
        {
            // shutdown_port instead of shutdown_service: the module serves a named kernel
            // port (svcManageNamedPort, e.g. sys-tune's "tune"), not an sm service
            cJSON* svcItem = cJSON_GetObjectItem(toolboxFileContent, "shutdown_service");
            if (!svcItem) {
                svcItem = cJSON_GetObjectItem(toolboxFileContent, "shutdown_port");
                gracefulPort = svcItem != nullptr;
            }
            cJSON* cmdItem = cJSON_GetObjectItem(toolboxFileContent, "shutdown_cmd");

            // shutdown_service and shutdown_cmd are both required.
            // shutdown_timeout_ms is no longer read — the polling window is
            // hardcoded to 200 ms in tryGracefulShutdown (see above).
            if (svcItem && cJSON_IsString(svcItem)
                && cmdItem && cJSON_IsNumber(cmdItem)) {
                const char* svcStr = svcItem->valuestring;
                const size_t svcLen = std::strlen(svcStr);
                // libnx service names are at most 8 bytes (smEncodeName).
                if (svcLen > 0 && svcLen <= 8 && cmdItem->valueint >= 0) {
                    std::memcpy(gracefulSvc, svcStr, svcLen);
                    gracefulSvc[svcLen] = '\0';
                    gracefulCmd = static_cast<u32>(cmdItem->valueint);
                    gracefulOk  = true;
                }
            }
        }

        // Create formatted title ID string
        char titleIdBuffer[32];
        std::snprintf(titleIdBuffer, sizeof(titleIdBuffer), "%016lX", sysmoduleProgramId);

        module = {
            .listItem = nullptr,   // made in the constructor
            .programId = sysmoduleProgramId,
            .needReboot = static_cast<bool>(cJSON_IsTrue(rebootItem)),
            .displayName = listItemText,
            .titleIdStr = titleIdBuffer,
            .hasGracefulShutdown = gracefulOk,
            .gracefulShutdownIsPort = gracefulPort,
            .gracefulShutdownCmd = gracefulCmd,
        };
        // gracefulShutdownService is a fixed array — copy after aggregate init
        std::memcpy(module.gracefulShutdownService, gracefulSvc, sizeof(module.gracefulShutdownService));
        module.version = versionText;

        cJSON_Delete(toolboxFileContent);

        // Pre-build and cache the flag path
        std::snprintf(module.flagPath, FS_MAX_PATH, boot2FlagFormat, module.programId);
        
        // Pre-build and cache the folder path
        std::snprintf(module.folderPath, FS_MAX_PATH, boot2FlagFolder, module.programId);

        s_modules.push_back(std::move(module));
    }

    closedir(dir);

    /* Sort modules alphabetically by name using std::sort (faster than list::sort) */
    std::sort(s_modules.begin(), s_modules.end(),
        [](const SystemModule &a, const SystemModule &b) {
            return a.displayName < b.displayName;
        });

    s_scanned = true;
}
#endif

GuiMain::GuiMain() {
    if (!s_scanTried)
        scanModules();

    m_sysmoduleListItems.reserve(s_modules.size());
    for (const auto& info : s_modules) {
        SystemModule module = info;
        module.listItem = new AutoStartToggleListItem(
            s_showTitleIds ? module.titleIdStr : module.displayName, statusText(false, false), module.version);
        module.listItem->setVersionVisible(!s_showTitleIds);
        this->attachItem(module);
        m_sysmoduleListItems.push_back(std::move(module));
    }
}

// Dynamic: modules toggled at any time, and (Switch 1) static modules that declared a
// graceful-shutdown contract. Static: modules that need a reboot to start or stop.
static bool isDynamic(const SystemModule& module) {
    return !module.needReboot || module.hasGracefulShutdown;
}

void GuiMain::attachItem(const SystemModule &module) {
#if defined(__SWITCH2__)
    // A: started or stopped through HEN (on the IPC thread: a stop waits up to 5 s for the
    // plugin to close, then ends it); a static module is not. Y: auto start, the plugin
    // folder's flags/manual.flag (see scanModules).
    if (module.needReboot)
        module.listItem->isLocked = true;
    module.listItem->setClickListener([this, module](u64 click) -> bool {
        if (click & KEY_Y) {
            // Not while a start or stop runs (it may be moving the plugin into its folder)
            if (!m_ipcDone.load(std::memory_order_acquire))
                return true;
            ult::module::setAutoStart(module.pluginName, !this->hasFlag(module));
            // What is on the SD card now, shown right away
            s_flagCache[module.programId] = ult::module::autoStarts(module.pluginName);
            this->updateStatus(module, this->knownRunning(module));   // (no IPC on this thread)
            triggerSettingsFeedback();
            return true;
        }
        if (!(click & KEY_A))
            return false;
        if (module.needReboot) {
            // Started and stopped only at boot: the same "no" as a locked item anywhere
            module.listItem->shakeHighlight(tsl::FocusDirection::Right, true);
            return true;
        }
        // Not while a start or stop runs, or until its result is shown: waiting for it here
        // would hold up the render thread (a stop takes up to 5 s)
        if (!m_ipcDone.load(std::memory_order_acquire) || m_ipcThreadLive || m_statusThreadLive || !m_statusPrimed)
            return true;
        // The state shown (no IPC on this thread); asked only before the first pass has ended
        const int shown = this->knownRunning(module);
        if (shown >= 0 ? shown == 1 : this->isRunning(module)) {
            this->spawnIpcThread([module]() {
                if (!ult::module::stop(module.pluginName) && tsl::notification)
                    tsl::notification->showNow(ult::NOTIFY_HEADER + tr("Shutdown IPC has failed."), 22);
            });
        } else {
            this->spawnIpcThread([module]() {
                (void)ult::module::start(module.pluginName);
            });
        }
        return true;
    });
#else
    module.listItem->setClickListener([this, module](u64 click) -> bool {
        // Static modules without a graceful-shutdown contract cannot be
        // toggled at runtime — show the lock and ignore KEY_A entirely.
        // Static modules WITH a contract skip the lock (they live in the
        // Dynamic section and are handled in the KEY_A branch below).
        if (module.needReboot && !module.hasGracefulShutdown) {
            module.listItem->isLocked = true;
        }

        if (click & KEY_A) {
            if (module.needReboot && !module.hasGracefulShutdown) {
                // Cannot toggle at runtime — shake the highlight exactly as
                // a locked trackbar does (FocusDirection::Right), so the user
                // gets the same visual "no" they'd see anywhere else in Tesla.
                // triggerWallFeedback (sound + haptics) is already fired by
                // ListItem::onClick when isLocked is true, so we only need the
                // visual shake here.
                module.listItem->shakeHighlight(tsl::FocusDirection::Right, true);
                return true;
            }
            if (!module.needReboot) {
                // -----------------------------------------------------------
                // Dynamic module — full toggle with graceful-first, force-kill
                // fallback.
                // -----------------------------------------------------------
                if (this->isRunning(module)) {
                    // Run on a background thread so the click animation plays
                    // freely — tryGracefulShutdown polls for up to 200ms, which
                    // would freeze the render thread and swallow the animation
                    // entirely if called synchronously here.
                    this->spawnIpcThread([this, module]() {
                        Result failRc = 0;
                        bool exited = tryGracefulShutdown(module, &failRc);

                        // Force-kill fallback for dynamic modules only.
                        // isRunning() re-check avoids a redundant terminate call
                        // in the race where the process exited between the timeout
                        // expiry and here.
                        if (!exited && this->isRunning(module)) {
                            pmshellTerminateProgram(module.programId);
                            // It declared a shutdown command and it didn't work: say so (it
                            // was stopped anyway, without its own cleanup)
                            if (module.hasGracefulShutdown && tsl::notification) {
                                // With the result when there is one (0: it got the command but
                                // didn't exit in time)
                                char rcText[16] = "";
                                if (failRc)
                                    std::snprintf(rcText, sizeof(rcText), " (0x%X)", failRc);
                                tsl::notification->showNow(ult::NOTIFY_HEADER + tr("Shutdown IPC has failed.") + rcText, 22);
                            }
                        }
                    });
                } else {
                    // Run on a background thread — pmshellLaunchProgram blocks
                    // until the process is actually created, which was eating the
                    // whole click-animation window before a single frame rendered.
                    this->spawnIpcThread([module]() {
                        /* Start process. */
                        const NcmProgramLocation programLocation{
                            .program_id = module.programId,
                            .storageID = NcmStorageId_None,
                        };
                        u64 pid = 0;
                        pmshellLaunchProgram(0, &programLocation, &pid);
                    });
                }
                return true;

            } else if (module.hasGracefulShutdown) {
                // -----------------------------------------------------------
                // Static module WITH graceful-shutdown contract.
                // Can be started and stopped via the overlay.
                // On stop: graceful shutdown only — NEVER force-kill.
                //   If the IPC doesn't exist, the command is rejected, or the
                //   process doesn't exit within the timeout, tryGracefulShutdown
                //   returns false and a notification is posted so the user knows
                //   the toggle did not take effect. State is unchanged.
                // On start: launch normally via pmshell.
                // -----------------------------------------------------------
                if (this->isRunning(module)) {
                    // Background thread — same reasoning as the dynamic path above.
                    this->spawnIpcThread([this, module]() {
                        const bool exited = tryGracefulShutdown(module);
                        if (!exited) {
                            // IPC unavailable, rejected, or timed out — state is
                            // unchanged. Fire a notification so the user knows.
                            if (tsl::notification)
                                tsl::notification->showNow(ult::NOTIFY_HEADER + tr("Shutdown IPC has failed."), 22);
                        }
                        // If exited == true, update() will flip the label to "Off"
                        // on the next tick — no manual setValue needed.
                    });
                } else {
                    // Background thread — same reasoning as the dynamic path above.
                    this->spawnIpcThread([module]() {
                        const NcmProgramLocation programLocation{
                            .program_id = module.programId,
                            .storageID = NcmStorageId_None,
                        };
                        u64 pid = 0;
                        pmshellLaunchProgram(0, &programLocation, &pid);
                    });
                }
                return true;
            }
        }

        if (click & KEY_Y) {
            // Boot2 flag toggle — available for all modules regardless of
            // whether they support runtime toggling.
            if (this->hasFlag(module)) {
                /* Remove boot2 flag file. */
                std::remove(module.flagPath);
            } else {
                /* Create flags directory if needed (cached path). */
                mkdir(module.folderPath, 0777);
                
                /* Create boot2 flag file. */
                FILE* flagFile = std::fopen(module.flagPath, "wb");
                if (flagFile)
                    std::fclose(flagFile);
            }
            // What is on the SD card now, shown right away
            s_flagCache[module.programId] = access(module.flagPath, F_OK) == 0;
            this->updateStatus(module);
            triggerSettingsFeedback();
            return true;
        }

        return false;
    });
#endif
}

GuiMain::~GuiMain() {
    // Signal that we're shutting down to skip any pending updates
    m_isActive = false;

    // Wait for any in-flight IPC thread before this object (which it uses) goes away
    reapIpcThread();
#if defined(__SWITCH2__)
    finishStatusPass(false);
#endif
    
    // Fast cleanup - vector destructor handles the rest
    //m_sysmoduleListItems.clear();
}

// Method to draw available RAM only
inline void drawMemoryWidget(auto renderer) {
    static char ramString[24];
    static tsl::Color ramColor = {0,0,0,0};
    static s32 ramWidth = 0;     // measured when ramString changes
    static s32 labelWidth = 0;   // measured once
    static u64 lastUpdateTick = 0;
    const u64 ticksPerSecond = armGetSystemTickFreq();
    
    const u64 currentTick = armGetSystemTick();
    
    // Update every second
    if (lastUpdateTick == 0 || currentTick - lastUpdateTick >= ticksPerSecond) {
        u64 RAM_Used_system_u = 0, RAM_Total_system_u = 0;
#if !defined(__SWITCH2__)
        svcGetSystemInfo(&RAM_Used_system_u, 1, INVALID_HANDLE, 2);
        svcGetSystemInfo(&RAM_Total_system_u, 0, INVALID_HANDLE, 2);
#else
        // svcGetSystemInfo is not allowed here on Switch 2 (as Ultrahand reads it there): the
        // process's total memory is what it uses plus what is still free in the System limit
        // it shares with the system services, so total less used is the system memory free
        {
            u64 total = 0, used = 0;
            if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
                R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
                total > used) {
                RAM_Total_system_u = total;
                RAM_Used_system_u  = used;
            }
        }
#endif
        
        const u64 freeRamBytes = RAM_Total_system_u - RAM_Used_system_u;
        
        float value;
        const char* unit;
        
        if (freeRamBytes >= 1024ULL * 1024 * 1024) {
            value = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f * 1024.0f);
            unit = "GB";
        } else {
            value = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f);
            unit = "MB";
        }
        
        int decimalPlaces;
        if (value >= 1000.0f) {
            decimalPlaces = 0;
        } else if (value >= 100.0f) {
            decimalPlaces = 1;
        } else if (value >= 10.0f) {
            decimalPlaces = 2;
        } else {
            decimalPlaces = 3;
        }
        
        std::snprintf(ramString, sizeof(ramString), "%.*f %s %s", decimalPlaces, value, unit, ult::FREE.c_str());
        
        const float freeRamMB = static_cast<float>(freeRamBytes) / (1024.0f * 1024.0f);
        
        if (freeRamMB >= 9.0f){
            ramColor = tsl::healthyRamTextColor;
        } else if (freeRamMB >= 5.0f) {
            ramColor = tsl::neutralRamTextColor;
        } else {
            ramColor = tsl::badRamTextColor;
        }
        
        ramWidth = renderer->getTextDimensions(ramString, false, 20).first;
        lastUpdateTick = currentTick;
    }
    
    if (ult::useDividerLines)   // Theme Settings > Divider Lines (widget | title divider)
        renderer->drawRect(235, 15, 1, 66, renderer->aWithOpacity(tsl::topSeparatorColor));

    if (!ult::hideWidgetBackdrop) {
        if (!ult::hideWidgetBorder) {
            renderer->drawUniformRoundedRect(
                246, 16,
                (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215) - 2,
                64, renderer->a(tsl::widgetBackdropColor)
            );
        } else {
            renderer->drawUniformRoundedRect(
                245, 15,
                (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215),
                66, renderer->a(tsl::widgetBackdropColor)
            );
        }
    }
    if (!ult::hideWidgetBorder) {
        // Mirror drawWidget()'s animated colour-wheel border: identical anchor
        // colours, 10s rotation and reverseFlow=false, gated by the same
        // ult::dynamicWidgetBorder toggle. When that's off, &w2 -> nullptr and
        // the border is the plain widgetBorderColor exactly as before.
        const tsl::Switch2Wheel w2 = tsl::makeSwitch2Wheel(
            tsl::s2WidgetBorderColor1,      // anchor[0] UR -- fixed peak
            tsl::s2WidgetBorderColor2,      // anchor[2] LL -- fixed peak
            tsl::s2WidgetBorderColor3,      // anchor[1] LR -- hero bright
            tsl::s2WidgetBorderColor3Deep,  // anchor[1] LR -- hero deep
            tsl::s2WidgetBorderColor4,      // anchor[3] UL -- hero bright
            tsl::s2WidgetBorderColor4Deep,  // anchor[3] UL -- hero deep
            10.0,
            false
        );
        renderer->drawUniformRoundedRectBorder(
            245, 15,
            (ult::extendedWidgetBackdrop ? tsl::cfg::FramebufferWidth - 255 : tsl::cfg::FramebufferWidth - 215),
            66, 3, renderer->a(tsl::widgetBorderColor),
            ult::dynamicWidgetBorder ? &w2 : nullptr
        );
    }

    const int backdropCenterX = 245 + ((tsl::cfg::FramebufferWidth - 255) >> 1);
    
    // First line: "System" label
    size_t y_offset = 44 + 2 - 1;  // Same as the clock y_offset in the reference code
    const char* systemLabel = ult::SYSTEM_RAM.c_str();
    
    if (!labelWidth)
        labelWidth = renderer->getTextDimensions(systemLabel, false, 20).first;
    if (ult::centerWidgetAlignment) {
        renderer->drawString(systemLabel, false, backdropCenterX - (labelWidth >> 1), y_offset, 20, tsl::headerTextColor);
    } else {
        renderer->drawString(systemLabel, false, tsl::cfg::FramebufferWidth - labelWidth - 25, y_offset, 20, tsl::headerTextColor);
    }
    
    // Second line: RAM info
    y_offset += 22;  // Same spacing as in the reference code
    
    if (ult::centerWidgetAlignment) {
        const int currentX = backdropCenterX - (ramWidth >> 1);
        renderer->drawString(ramString, false, currentX, y_offset, 20, ramColor);
    } else {
        renderer->drawString(ramString, false, tsl::cfg::FramebufferWidth - ramWidth - 25, y_offset, 20, ramColor);
    }
}

tsl::elm::Element* GuiMain::createUI() {
    auto* rootFrame = new tsl::elm::HeaderOverlayFrame(97);
    rootFrame->setHeader(new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
        renderer->drawString("Sysmodules", false, 20, 52, 32, tsl::defaultOverlayColor);
        renderer->drawString(VERSION, false, 20, 75, 15, tsl::bannerVersionTextColor);

        drawMemoryWidget(renderer);
    }));

    if (s_modules.empty()) {
        // No sysmodules: a large symbol with a message under it, centered, as Ultrahand
        // shows for an empty selection (the message shrinks to fit if a translation is long)
        auto* emptyList = new tsl::elm::List();
        emptyList->addItem(new tsl::elm::CustomDrawer([description = tr(s_scanned ? "No sysmodules found!" : "Scan failed!"),
                                                       size = 0u, iconX = 0, textX = 0](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) mutable {
            if (!size) {
                const s32 screenW = static_cast<s32>(tsl::cfg::FramebufferWidth);
                size  = fitFontSize(renderer, description, 25, screenW - 40);
                iconX = (screenW - static_cast<s32>(renderer->getTextDimensions("\uE150", false, 90).first)) / 2;
                textX = (screenW - static_cast<s32>(renderer->getTextDimensions(description, false, size).first)) / 2;
            }
            renderer->drawString("\uE150", false, iconX, 324, 90, tsl::defaultTextColor);
            renderer->drawString(description, false, textX, 410, size, tsl::defaultTextColor);
        }));

        rootFrame->setContent(emptyList);
        return rootFrame;
    }

    tsl::elm::List* sysmoduleList = new tsl::elm::List();

    // One page: the Dynamic section, then the Static one (each only when it has modules)
    for (const bool dynamic : {true, false}) {
        if (std::none_of(this->m_sysmoduleListItems.begin(), this->m_sysmoduleListItems.end(),
                         [dynamic](const SystemModule& module) { return isDynamic(module) == dynamic; }))
            continue;
        if (dynamic) {
            sysmoduleList->addItem(new tsl::elm::CategoryHeader(
                tr("Dynamic") + "   " + tr("Auto Start") + "   " + tr("Toggle"), true));
            sysmoduleList->addItem(hintLine("These sysmodules can be toggled at any time."), 30);
        } else {
            sysmoduleList->addItem(new tsl::elm::CategoryHeader(tr("Static") + "   " + tr("Auto Start"), true));
            sysmoduleList->addItem(hintLine("These sysmodules need a reboot to work."), 30);
        }
        for (const auto& module : this->m_sysmoduleListItems) {
            if (isDynamic(module) != dynamic)
                continue;
            module.listItem->enableShortHoldKey();
            if (!dynamic)
                module.listItem->disableClickAnimation();
            sysmoduleList->addItem(module.listItem);
        }
    }

    // Every toggle in its real state before the list is first drawn: set later, it would be
    // drawn Off and then slide to On as the list opens. (Switch 2: one check per plugin with
    // HEN, on one session, as the overlay opens; after that only after a start or stop, off the
    // render thread, see update().)
#if defined(__SWITCH2__)
    {
        // Asked while the versions were read (scanModules); else now, on one HEN session
        std::unordered_map<std::string, bool> states;
        if (!takeOpenStates(states)) {
            std::vector<std::string> names;
            names.reserve(this->m_sysmoduleListItems.size());
            for (const auto& module : this->m_sysmoduleListItems)
                names.push_back(module.pluginName);
            const std::vector<bool> active = ult::module::activeStates(names);
            for (size_t i = 0; i < names.size(); ++i)
                states[names[i]] = active[i];
        }
        for (const auto& module : this->m_sysmoduleListItems) {
            const auto it = states.find(module.pluginName);
            this->updateStatus(module, it != states.end() && it->second ? 1 : 0);
        }
    }
#else
    for (const auto& module : this->m_sysmoduleListItems)
        this->updateStatus(module);
#endif
    this->m_statusPrimed = true;

    rootFrame->setContent(sysmoduleList);
    return rootFrame;
}

void GuiMain::update() {
    // Early exit if shutting down - avoids unnecessary work during cleanup
    if (!m_isActive)
        return;

    // Reap a finished IPC thread. m_ipcDone is set by the thread itself just
    // before it returns, so this join is always instantaneous — we never wait.
    if (m_ipcDone.load(std::memory_order_acquire) && m_ipcThreadLive) {
        reapIpcThread();
        m_statusPrimed = false;   // a module was started or stopped: check them all next frame
    }

    // Grey out the A+OK footer hint when the focused item is a static module
    // (needReboot=true, no graceful shutdown) — pressing A on these does nothing
    // actionable, so the focused color would be misleading. tsl's own loop will
    // snap it back to true the instant focus moves to any other element, so
    // there is no risk of it staying grey if the user navigates away.
    {
        tsl::elm::Element* focused = this->getFocusedElement();
        bool onStatic = false;
        if (focused) {
            for (const auto& module : m_sysmoduleListItems) {
                if (module.needReboot && !module.hasGracefulShutdown &&
                    module.listItem == focused) {
                    onStatic = true;
                    break;
                }
            }
        }
        if (onStatic)
            selectIsUsingFocusedColor = false;
    }

    if (this->m_sysmoduleListItems.empty())
        return;

#if defined(__SWITCH2__)
    // A finished pass: its results shown
    if (this->m_statusThreadLive && this->m_statusDone.load(std::memory_order_acquire))
        this->finishStatusPass(true);
    // A new pass after each start or stop (one at a time, not during an action: it would see
    // the state before it); nothing in between. (The list opens with its state: createUI.)
    if (!this->m_statusPrimed && !this->m_statusThreadLive && m_ipcDone.load(std::memory_order_acquire))
        this->m_statusPrimed = this->startStatusPass();
    return;
#endif

    // First frame: every module, so the list opens with its real state
    if (!this->m_statusPrimed) {
        this->m_statusPrimed = true;
        for (const auto& module : this->m_sysmoduleListItems)
            this->updateStatus(module);
        return;
    }

    // Then one module every other frame (a full pass is well under a second at 60 fps),
    // so the checks never stack up in a single frame
    static u32 counter = 0;
    if (counter++ & 1)
        return;
    if (this->m_statusIndex >= this->m_sysmoduleListItems.size())
        this->m_statusIndex = 0;
    this->updateStatus(this->m_sysmoduleListItems[this->m_statusIndex++]);
}

// ----------------------------------------------------------------------------
// spawnIpcThread
//
// Runs `action` on a dedicated thread so the render thread never blocks
// mid-animation. The click animation is stamped at KEY_A press time inside
// ListItem::onClick and plays on the render thread — if the IPC call that
// follows (pmshellLaunchProgram, pmshellTerminateProgram, or the 200ms
// tryGracefulShutdown polling loop) ran on the same thread it would freeze
// every frame until it returned, cutting the animation short or killing it
// entirely before a single frame could render it.
//
// Serialisation: if a previous thread is still alive when a new click fires,
// we join it first. In practice the old thread is already finished or within
// milliseconds of finishing (the user's reaction time is >100ms; the IPC
// calls complete well before that), so the join is effectively free.
//
// Lifetime: the thread sets m_ipcDone = true just before returning.
// update() sees that flag and calls join() on the next tick — a guaranteed
// instant join since the thread has already exited. This keeps the thread
// in a valid, joinable-until-reaped state and avoids detach() (which would
// let a dying thread touch freed GuiMain memory after the overlay closes).
// ----------------------------------------------------------------------------
void GuiMain::ipcThreadEntry(void* arg) {
    GuiMain* self = static_cast<GuiMain*>(arg);
    self->m_ipcAction();
    self->m_ipcDone.store(true, std::memory_order_release);
}

void GuiMain::reapIpcThread() {
    if (!m_ipcThreadLive)
        return;
    threadWaitForExit(&m_ipcThread);
    threadClose(&m_ipcThread);
    m_ipcThreadLive = false;
}

void GuiMain::spawnIpcThread(std::function<void()> action) {
    // Serialise: wait for any previous thread that is still technically live.
    // This is the "overlapping click" guard — extremely rare, essentially free.
    reapIpcThread();

    m_ipcAction = std::move(action);
    m_ipcDone.store(false, std::memory_order_release);
    if (R_SUCCEEDED(pluginThreadCreate(&m_ipcThread, ipcThreadEntry, this, nullptr, 0x10000, 0x2C))) {
        if (R_SUCCEEDED(threadStart(&m_ipcThread))) {
            m_ipcThreadLive = true;
            return;
        }
        threadClose(&m_ipcThread);
    }
    // No thread: run it here (the click animation waits, but the action still happens)
    m_ipcAction();
    m_ipcDone.store(true, std::memory_order_release);
}

bool GuiMain::handleInput(u64 keysDown, u64 keysHeld, const HidTouchState &touchPos, HidAnalogStickState leftJoyStick, HidAnalogStickState rightJoyStick) {
#if !defined(__SWITCH2__)   // (Switch 2: plugins have no title IDs of their own)
    if (keysDown & KEY_MINUS) {
        toggleTitleIdDisplay();
        return true;
    }
#endif

    // Side-note: Not sure why it is needed, but for some reason the Overlay handleInput is being canabolized. Added to ensnsure behavior.
    // Navigational boundary cases for handling wrapping
    static bool lastDirectionPressed = true;
    const bool directionPressed = ((keysHeld & KEY_UP) || (keysHeld & KEY_DOWN) || (keysHeld & KEY_LEFT) || (keysHeld & KEY_RIGHT));

    if (!directionPressed && lastDirectionPressed)
        tsl::elm::s_directionalKeyReleased.store(true, std::memory_order_release);
    else if (directionPressed && lastDirectionPressed)
        tsl::elm::s_directionalKeyReleased.store(false, std::memory_order_release);

    lastDirectionPressed = directionPressed;

    return false;
}

void GuiMain::toggleTitleIdDisplay() {
    s_showTitleIds = !s_showTitleIds;
    
    // Update all list items with either title ID or display name
    for (auto& module : this->m_sysmoduleListItems) {
        if (s_showTitleIds) {
            module.listItem->setText(module.titleIdStr);
        } else {
            module.listItem->setText(module.displayName);
        }
        module.listItem->setVersionVisible(!s_showTitleIds);
    }
    
    // Trigger feedback
    triggerSettingsFeedback();
}

#if defined(__SWITCH2__)
void GuiMain::statusThreadEntry(void* arg) {
    GuiMain* self = static_cast<GuiMain*>(arg);
    const std::vector<bool> active = ult::module::activeStates(self->m_statusNames);   // (one HEN session)
    for (size_t i = 0; i < active.size() && i < self->m_statusRunning.size(); ++i)
        self->m_statusRunning[i] = active[i] ? 1 : 0;
    self->m_statusDone.store(true, std::memory_order_release);
}

bool GuiMain::startStatusPass() {
    m_statusNames.clear();
    for (const auto& module : m_sysmoduleListItems)
        m_statusNames.push_back(module.pluginName);
    m_statusRunning.assign(m_statusNames.size(), 0);
    m_statusDone.store(false, std::memory_order_release);
    // Below the render thread, as the IPC thread
    if (R_SUCCEEDED(pluginThreadCreate(&m_statusThread, statusThreadEntry, this, nullptr, 0x8000, 0x2C))) {
        if (R_SUCCEEDED(threadStart(&m_statusThread))) {
            m_statusThreadLive = true;
            return true;
        }
        threadClose(&m_statusThread);
    }
    return false;   // (tried again next frame)
}

void GuiMain::finishStatusPass(bool apply) {
    if (!m_statusThreadLive)
        return;
    threadWaitForExit(&m_statusThread);
    threadClose(&m_statusThread);
    m_statusThreadLive = false;
    if (!apply || m_statusRunning.size() != m_sysmoduleListItems.size())
        return;
    for (size_t i = 0; i < m_sysmoduleListItems.size(); ++i)
        this->updateStatus(m_sysmoduleListItems[i], m_statusRunning[i]);
}

int GuiMain::knownRunning(const SystemModule &module) const {
    const auto shown = m_shownState.find(module.programId);
    return shown == m_shownState.end() ? -1 : (shown->second & 1);
}
#endif

void GuiMain::updateStatus(const SystemModule &module, int known) {
    const bool running = known >= 0 ? known != 0 : this->isRunning(module);
    const bool hasFlag = this->hasFlag(module);

    // Only touch the list item when something changed
    const u8 state = (running ? 1 : 0) | (hasFlag ? 2 : 0);
    const auto shown = this->m_shownState.find(module.programId);
    if (shown != this->m_shownState.end() && shown->second == state)
        return;
    this->m_shownState[module.programId] = state;

    module.listItem->setValue(statusText(running, hasFlag), !running);

    // Switch 2 style: the sliding pill mirrors the running state and the circle
    // colour mirrors the auto-start (boot2) flag. Both are no-ops in legacy
    // style (drawValue ignores them there). setRunning only animates on a real
    // change; the first call here snaps to the true state with no slide.
    module.listItem->setRunning(running);
    module.listItem->setAutoStart(hasFlag);
}

bool GuiMain::hasFlag(const SystemModule &module) {
#if defined(__SWITCH2__)
    // kaiHEN starts it at boot (no flags/manual.flag). Read by the scan, then kept up to date by Y.
    const auto it = s_flagCache.find(module.programId);
    if (it != s_flagCache.end())
        return it->second;
    const bool flag = ult::module::autoStarts(module.pluginName);
    s_flagCache[module.programId] = flag;
    return flag;
#else
    // Read from the SD card once, then kept up to date by the Y toggle
    const auto it = s_flagCache.find(module.programId);
    if (it != s_flagCache.end())
        return it->second;
    const bool flag = access(module.flagPath, F_OK) == 0;
    s_flagCache[module.programId] = flag;
    return flag;
#endif
}

bool GuiMain::isRunning(const SystemModule &module) {
#if defined(__SWITCH2__)
    return ult::module::isActive(module.pluginName);
#else
    u64 pid = 0;
    return R_SUCCEEDED(pmdmntGetProcessId(&pid, module.programId)) && pid > 0;
#endif
}