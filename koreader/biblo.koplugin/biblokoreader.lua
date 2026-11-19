-- Open a loan in KOReader's own EPUB reader without passing it to the
-- library file manager, book history, or persistent document caches.
local BibloApi = require("bibloapi")
local LoanFile = require("bibloloanfile")
local BookList = require("ui/widget/booklist")
local CreDocument = require("document/credocument")
local Device = require("device")
local DocCache = require("document/doccache")
local DocumentRegistry = require("document/documentregistry")
local DocSettings = require("docsettings")
local Event = require("ui/event")
local Kit = require("biblokit")
local PluginLoader = require("pluginloader")
local ReaderUI = require("apps/reader/readerui")
local ReadCollection = require("readcollection")
local ReadHistory = require("readhistory")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local _ = require("bibloi18n")

local Native = {}

function Native.open(book)
    if ReaderUI.instance then return false end
    local args = { reader = book.reader }
    local bytes = BibloApi:loanEpub(book.reader)
    if not bytes then return false end
    local file = LoanFile.open(bytes)
    bytes = nil
    if not file then return false end

    local undo, check, document, widget = {}, nil, nil, nil
    local finished, opened, reloading = false, false, false
    local sessionSettings
    local function patch(module, name, wrap)
        local original, own = module[name], rawget(module, name)
        module[name] = wrap(original)
        table.insert(undo, function() module[name] = own end)
    end
    local function suppressFile(module, name)
        patch(module, name, function(original)
            return function(self, path, ...)
                if path ~= file.path then return original(self, path, ...) end
            end
        end)
    end
    local function finish()
        if finished then return end
        finished = true
        if check then UIManager:unschedule(check) end
        for i = #undo, 1, -1 do pcall(undo[i]) end
        file.close()
        if opened then BibloApi:call("close_loan_reader", args) end
    end

    local function discardPartialReader()
        if document and DocumentRegistry:getReferenceCount(file.path) then
            if widget then pcall(widget.handleEvent, widget, Event:new("CloseDocument")) end
            pcall(document.close, document)
        end
        if ReaderUI.instance == widget then ReaderUI.instance = nil end
        Device:setIgnoreInput(false)
        Device.input:inhibitInputUntil(0.2)
    end

    local ok = pcall(function()
        -- KOReader uses this same no-cache mode for temporary CREngine work.
        -- Biblo opens from the file manager so no regular book is open here.
        local cre = CreDocument:engineInit()
        cre.initCache("", 0, true, 40)
        table.insert(undo, CreDocument.cacheInit)

        suppressFile(ReadHistory, "addItem")
        suppressFile(ReadCollection, "addItem")
        suppressFile(DocCache, "serialize")
        patch(ReadHistory, "updateLastBookTime", function() return function() end end)
        patch(DocSettings, "getSidecarDir", function(original)
            return function(self, path, ...)
                if path == file.path then return file.dir .. "/loan.sdr" end
                return original(self, path, ...)
            end
        end)
        patch(DocSettings, "open", function(original)
            return function(self, path)
                if path ~= file.path then return original(self, path) end
                if not sessionSettings then
                    sessionSettings = original(self, path)
                    sessionSettings:makeFalse("partial_rerendering")
                    sessionSettings.flush = function() end
                end
                return sessionSettings
            end
        end)
        patch(DocSettings, "saveSettingsArcFile", function(original)
            return function(settings, ...)
                if settings:readSetting("doc_path") ~= file.path then return original(settings, ...) end
            end
        end)
        for _, name in ipairs({ "setBookInfoCache", "setBookInfoCacheProperty" }) do
            patch(BookList, name, function(original)
                return function(path, ...)
                    if path ~= file.path then return original(path, ...) end
                end
            end)
        end

        local provider
        for _, item in ipairs(DocumentRegistry:getProviders(file.path) or {}) do
            if item.provider.provider == "crengine" then provider = item.provider break end
        end
        assert(provider)
        local showWidget
        local ScopedReader = ReaderUI:extend{
            init = function(self)
                widget = self
                -- Third-party reader plugins may export annotations or copy
                -- documents. Keep KOReader's built-in reader modules.
                local load = PluginLoader.loadPlugins
                PluginLoader.loadPlugins = function() return {} end
                local success, err = pcall(ReaderUI.init, self)
                PluginLoader.loadPlugins = load
                if not success then error(err) end
            end,
            registerModule = function(self, name, module, ...)
                if name == "screenshot" then module.onScreenshot = function() return true end end
                return ReaderUI.registerModule(self, name, module, ...)
            end,
            dealWithLoadDocumentFailure = function() error("Failed to load the loan in CREngine") end,
            onHome = function(self) self:onClose() return true end,
            onSuspend = function(self) self:onClose() return true end,
            -- Opening another document can still use the stock file manager.
            showFileManager = function(self, path, ...)
                if path ~= file.path and path ~= nil then return ReaderUI.showFileManager(self, path, ...) end
            end,
            reloadDocument = function(self, after_close, seamless, after_open)
                self:handleEvent(Event:new("CloseReaderMenu"))
                self:handleEvent(Event:new("CloseConfigMenu"))
                self.highlight:onClose()
                reloading = true
                self:onClose(false)
                reloading = false
                local ok = pcall(function()
                    if after_close then after_close(file.path, provider) end
                    showWidget(seamless, after_open, true)
                end)
                if not ok then
                    discardPartialReader()
                    finish()
                    Kit.notice(_("Could not open the e-book."))
                end
                return true
            end,
            onCloseWidget = function(self)
                if self.document then
                    self:handleEvent(Event:new("CloseDocument"))
                    self:closeDocument()
                end
                ReaderUI.onCloseWidget(self)
                if not reloading then finish() end
            end,
        }
        showWidget = function(seamless, after_open, restoring)
            document = assert(DocumentRegistry:openDocument(file.path, provider))
            widget = ScopedReader:new{
                dimen = Device.screen:getSize(),
                covers_fullscreen = true,
                document = document,
                reloading = restoring,
                after_open_callback = after_open,
            }
            opened = true
            Device.screen:setWindowTitle(widget.doc_props.display_title)
            Device:notifyBookState(widget.doc_props.display_title, document)
            UIManager:show(widget, seamless and "ui" or "full")
        end
        UIManager:broadcastEvent(Event:new("ShowingReader"))
        showWidget()
    end)
    if not ok then
        logger.warn("Biblo: native loan reader could not open the EPUB")
        discardPartialReader()
        opened = false
        finish()
        return false
    end

    check = function()
        if finished then return end
        local active, err = BibloApi:call("loan_reader_status", args)
        if active then
            UIManager:scheduleIn(1, check)
        else
            -- Menus and dictionary dialogs can still show the loan's text.
            local overlays = {}
            for i = #UIManager._window_stack, 1, -1 do
                local current = UIManager._window_stack[i].widget
                if current == widget then break end
                overlays[#overlays + 1] = current
            end
            for _, overlay in ipairs(overlays) do UIManager:close(overlay) end
            widget:onClose()
            Kit.notice(err)
        end
    end
    UIManager:scheduleIn(1, check)
    return true
end

return Native
