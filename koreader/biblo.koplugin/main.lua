local Dispatcher = require("dispatcher")
local UIManager = require("ui/uimanager")
local WidgetContainer = require("ui/widget/container/widgetcontainer")
local _ = require("bibloi18n")

local Biblo = WidgetContainer:extend{
    name = "biblo",
    is_doc_only = false,
}

function Biblo:onDispatcherRegisterActions()
    Dispatcher:registerAction("biblo_show_catalog",
        {category="none", event="ShowBibloCatalog", title=_("Biblo"), filemanager=true,}
    )
end

function Biblo:init()
    self:onDispatcherRegisterActions()
    self.ui.menu:registerToMainMenu(self)
    -- BIBLO_DEMO opens a screen at startup, for screenshots; see App:runDemo.
    local demo = os.getenv("BIBLO_DEMO")
    if demo and demo ~= "" and not Biblo.demo_started and not self.ui.view then
        Biblo.demo_started = true
        UIManager:scheduleIn(1, function()
            local app = self:showCatalog()
            if demo ~= "frontpage" then
                UIManager:scheduleIn(1, function() app:runDemo(demo) end)
            end
        end)
    end
end

--- Opens Biblo over the file manager; closing it refreshes the file list.
function Biblo:showCatalog()
    local App = require("bibloapp")
    local ui = self.ui
    local app = App.new(function()
        local FileManager = require("apps/filemanager/filemanager")
        if FileManager.instance then
            ui:onRefresh()
        else
            FileManager:showFiles(G_reader_settings:readSetting("download_dir"))
        end
    end)
    app:open()
    return app
end

function Biblo:onShowBibloCatalog()
    self:showCatalog()
    return true
end


function Biblo:addToMainMenu(menu_items)
    if not self.ui.view then
        menu_items.biblo = {
            text = _("Biblo"),
            sorting_hint = "search",
            callback = function() self:showCatalog() end
        }
        local available = require("bibloapi"):call("offline_loan_available")
        if available and available.available then
            menu_items.biblo_offline = {
                text = _("Offline book"),
                sorting_hint = "search",
                callback = function() require("bibloapp").new(function() end):openOfflineLoan() end,
            }
        end
    end
end

return Biblo
