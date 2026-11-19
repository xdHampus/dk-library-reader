#pragma once

#include <gtk/gtk.h>

#include "core.h"

enum class ReaderExit { Closed, Expired, Failed };

ReaderExit runReaderView(GtkWindow* parent, Core& core, const std::string& title,
                         const biblo::json& book, const biblo::json& labels);
