-- bibloi18n, not KOReader's gettext: it has the Danish. "name" stays for
-- when the plugin is disabled; KOReader then loads only this file.
local _ = require("bibloi18n")
return {
    name = "biblo",
    fullname = _("Biblo"),
    description = _([[Borrow e-books and audiobooks from Danish public libraries through Biblo, the libraries' digital lending service (formerly eReolen).]]),
}
