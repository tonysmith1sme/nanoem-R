/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#pragma once
#ifndef NANOEM_EMAPP_INTERNAL_IMGUI_DRAWORDERSTATE_H_
#define NANOEM_EMAPP_INTERNAL_IMGUI_DRAWORDERSTATE_H_

#include "emapp/Project.h"

namespace nanoem {
namespace internal {
namespace imgui {

class BaseNonModalDialogWindow;

class DrawOrderState {
public:
    enum Type { kModel, kAccessory };
    DrawOrderState(Project *project, Type type);
    bool draw(BaseNonModalDialogWindow *window, Project *project, const char *id);
    void move(Project *project, int delta);
    void setBoundary(Project *project, int value);
    void cancel(Project *project);

private:
    bool accepts(IDrawable *drawable) const;
    void refresh(Project *project);
    void select(IDrawable *drawable);
    void commitName();
    void confirm(Project *project);
    const char *name(IDrawable *drawable) const;

    typedef tinystl::unordered_map<IDrawable *, String, TinySTLAllocator> NameMap;
    Type m_type;
    Project::DrawableList m_originalOrder;
    Project::DrawableList m_items;
    IDrawable *m_selected;
    int m_originalBoundary;
    bool m_moved;
    bool m_changedBoundary;
    bool m_scrollToSelection;
    NameMap m_names;
    char m_nameBuffer[1024];
};

} /* namespace imgui */
} /* namespace internal */
} /* namespace nanoem */

#endif /* NANOEM_EMAPP_INTERNAL_IMGUI_DRAWORDERSTATE_H_ */
