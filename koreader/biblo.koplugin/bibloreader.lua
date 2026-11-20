-- Protected books use KOReader's bundled MuPDF and image viewer. The
-- renderer gets an in-memory EPUB so it can resolve the book's styles,
-- images and fonts without putting the opened book in the file manager.
local Device = require("device")
local DrawContext = require("ffi/drawcontext")
local ImageViewer = require("ui/widget/imageviewer")
local Kit = require("biblokit")
local MuPDF = require("ffi/mupdf")
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")

local Reader = {}

function Reader.open(book, lease, bytes)
    local doc, viewer
    local finished = false

    local function finish()
        if finished then return end
        finished = true
        if doc then doc:close() end
        doc, bytes = nil, nil
        lease:close()
    end

    local screen = Device.screen
    local width, height = screen:getWidth(), screen:getHeight()
    local page_count
    local opened = pcall(function()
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
        if not lease:valid() then
            if lease.expire then lease.expire() end
            return
        end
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

    local title = book.title or _("Read")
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
    UIManager:show(viewer)
    lease:watch(function(err)
        viewer:onClose()
        Kit.notice(err)
    end)
end

return Reader
