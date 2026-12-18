/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_INTERNAL_IMGUI_ACCESSORYDRAWORDERDIALOG_H_
#define NANOEM_EMAPP_INTERNAL_IMGUI_ACCESSORYDRAWORDERDIALOG_H_

#include "emapp/internal/imgui/BaseNonModalDialogWindow.h"
#include "emapp/internal/imgui/DrawOrderState.h"

namespace nanoem {
namespace internal {
namespace imgui {

struct AccessoryDrawOrderDialog : BaseNonModalDialogWindow {
    static const char *const kIdentifier;
    AccessoryDrawOrderDialog(Project *project, BaseApplicationService *applicationPtr);
    bool draw(Project *project) NANOEM_DECL_OVERRIDE;

    DrawOrderState m_orderState;
};

} /* namespace imgui */
} /* namespace internal */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_INTERNAL_IMGUI_ACCESSORYDRAWORDERDIALOG_H_ */
