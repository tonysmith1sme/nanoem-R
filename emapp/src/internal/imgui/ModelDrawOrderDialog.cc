/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/internal/imgui/ModelDrawOrderDialog.h"

namespace nanoem {
namespace internal {
namespace imgui {

const char *const ModelDrawOrderDialog::kIdentifier = "dialog.model.order.draw";

ModelDrawOrderDialog::ModelDrawOrderDialog(Project *project, BaseApplicationService *applicationPtr)
    : BaseNonModalDialogWindow(applicationPtr)
    , m_orderState(project, DrawOrderState::kModel)
{
}

bool
ModelDrawOrderDialog::draw(Project *project)
{
    return m_orderState.draw(this, project, kIdentifier);
}

} /* namespace imgui */
} /* namespace internal */
} /* namespace nanoem */
