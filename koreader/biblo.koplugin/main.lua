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
    -- BIBLO_DEMO opens a screen at startup, for screenshots; see BibloCatalog:runDemo.
    local demo = os.getenv("BIBLO_DEMO")
    if demo and demo ~= "" and not Biblo.demo_started and not self.ui.view then
        Biblo.demo_started = true
        UIManager:scheduleIn(1, function()
            local catalog = self:showCatalog()
            if demo ~= "frontpage" then
                UIManager:scheduleIn(1, function() catalog:runDemo(demo) end)
            end
        end)
    end
end

function Biblo:showCatalog()
    local BibloCatalog = require("biblocatalog")
    local filemanagerRefresh = function() self.ui:onRefresh() end
    function BibloCatalog:onClose()
        UIManager:close(self)
        local FileManager = require("apps/filemanager/filemanager")
        if FileManager.instance then
            filemanagerRefresh()
        else
            FileManager:showFiles(G_reader_settings:readSetting("download_dir"))
        end
    end
    return BibloCatalog:showCatalog()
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
    end
end

return Biblo
