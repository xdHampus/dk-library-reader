-- Protected books use KOReader's bundled MuPDF and image viewer. The
-- renderer gets an in-memory EPUB so it can resolve the book's styles,
-- images and fonts without putting the opened book in the file manager.
local BibloApi = require("bibloapi")
local Device = require("device")
local DrawContext = require("ffi/drawcontext")
local ImageViewer = require("ui/widget/imageviewer")
local Kit = require("biblokit")
local MuPDF = require("ffi/mupdf")
local TitleBar = require("ui/widget/titlebar")
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")

local Reader = {}

function Reader.open(book)
    local bytes, doc, viewer, check
    local finished = false

    local function finish()
        if finished then return end
        finished = true
        if check then UIManager:unschedule(check) end
        if doc then doc:close() end
        doc, bytes = nil, nil
        BibloApi:call("close_loan_reader", { reader = book.reader })
    end

    local function active()
        if finished then return false end
        local ok, err = BibloApi:call("loan_reader_status", { reader = book.reader })
        if ok then return true end
        if viewer then viewer:onClose() else finish() end
        Kit.notice(err)
        return false
    end

    local screen = Device.screen
    local width, height = screen:getWidth(), screen:getHeight()
    local page_count
    local opened = pcall(function()
        bytes = BibloApi:loanEpub(book.reader)
        if not bytes then return end
        -- The MuPDF stream borrows this buffer, so keep it until doc:close().
        doc = MuPDF.openDocumentFromText(bytes, "application/epub+zip")
        doc:setColorRendering(screen:isColorEnabled())
        if doc:isDocumentReflowable() then
            local scale = width / 420
            doc:layoutDocument(420, (height - screen:scaleBySize(100)) / scale, 14)
        end
        page_count = doc:getPages()
    end)
    if not opened or not page_count or page_count < 1 then
        finish()
        return Kit.notice(_("Could not open the e-book."))
    end

    local function drawPage(number)
        if not active() then return end
        local page
        local ok, rendered = pcall(function()
            page = doc:openPage(number)
            local context = DrawContext.new()
            local w, h = page:getSize(context)
            if w <= 0 or h <= 0 then return end
            local scale = math.min(width / w, height / h)
            context:setZoom(scale)
            return page:draw_new(context, math.max(1, math.floor(w * scale)),
                math.max(1, math.floor(h * scale)), 0, 0)
        end)
        if page then page:close() end
        if not ok or not rendered then
            Kit.notice(_("Could not display this page."))
            return
        end
        return rendered
    end

    local first = drawPage(1)
    if not first then return finish() end

    local title = book.title or _("Offline book")
    viewer = ImageViewer:new{
        image = { first },
        images_list_nb = page_count,
        images_keep_pan_and_zoom = false,
        fullscreen = true,
        title_text = title,
    }
    function viewer:switchToImageNum(number)
        if number == self._images_list_cur then return end
        local image = drawPage(number)
        if not image then return end
        self._images_list[self._images_list_cur] = nil
        self._images_list[number] = image
        ImageViewer.switchToImageNum(self, number)
    end
    function viewer:onCloseWidget()
        ImageViewer.onCloseWidget(self)
        finish()
    end
    function viewer:onSuspend()
        return self:onClose()
    end
    function viewer:onSaveImageView()
        return true
    end
    if book.canSaveOffline then
        local title_bar = viewer.title_bar
        viewer.title_bar = TitleBar:new{
            width = viewer.width,
            align = "left",
            title = title,
            title_multilines = true,
            with_bottom_line = true,
            left_icon = "download",
            left_icon_tap_callback = function()
                if not active() then return end
                local ok, err = BibloApi:call("save_offline_loan", { reader = book.reader })
                Kit.notice(ok and _("Saved for offline reading") or err)
            end,
            close_callback = function() viewer:onClose() end,
            show_parent = viewer,
        }
        viewer:update()
        title_bar:free()
    end
    check = function()
        if active() then UIManager:scheduleIn(1, check) end
    end
    UIManager:show(viewer)
    UIManager:scheduleIn(1, check)
end

return Reader
