    // Keep only an appearance latch: Lua may destroy the tree between frames.
    bool editorSeen=false;

    void editorReset() { editorSeen=false; }

    struct EditorTree {
        size_t remaining=128;
        bool found=false;
        EditBox* box=nullptr;

        bool scan(Widget* w, unsigned depth=0, bool insideEdit=false) {
            if (depth>8 || !remaining) return false;
            --remaining;
            if (!w->getInheritedVisible()) return true;
            const bool wrapper=w->getTypeName()=="LuaTextEdit";
            if (wrapper) {
                if (found || !depth || !usable(w)) return false;
                found=true;
            }
            if (auto* edit=w->castType<EditBox>(false)) {
                if (!insideEdit || box) return false;
                box=edit;
            }
            // Lua layout templates add intermediate widgets. The actual
            // MyGUI EditBox must still be a direct child of LuaTextEdit.
            const auto children=w->getChildCount();
            if (children>remaining) return false;
            for (size_t i=0;i<children;++i)
                if (!scan(w->getChildAt(i),depth+1,wrapper)) return false;
            return true;
        }
    };

    void editorFocus() {
        Widget* root=nullptr;
        auto roots=Gui::getInstance().getEnumerator();
        while (roots.next()) {
            auto* w=roots.current();
            if (w->getName()!="OMWSE_Editor_v1" || !w->getInheritedVisible()) continue;
            if (editorSeen) return;
            if (root) {
                editorSeen=true;
                return;
            }
            root=w;
        }
        if (!root) return editorReset();
        // A refusal consumes this appearance too. Never grab focus later
        // when the user leaves another field or dismisses a modal.
        editorSeen=true;
        if (!usable(root) || root->getParent() || !root->getLayer()
            || root->getLayer()->getName()!="Windows") return;
        auto& input=InputManager::getInstance();
        auto* current=input.getKeyFocusWidget();
        if (input.isModalAny() || (current && current->getInheritedVisible())) return;
        auto windows=Gui::getInstance().getEnumerator();
        while (windows.next()) {
            auto* w=windows.current()->castType<Window>(false);
            if (w && w->getInheritedVisible() && child(w,"TopicsList")) return;
        }
        EditorTree tree;
        if (!tree.scan(root) || !usable(tree.box) || !tree.box->getNeedKeyFocus()
            || tree.box->getEditStatic() || tree.box->getEditReadOnly()
            || tree.box->getWidth()<=0 || tree.box->getHeight()<=0) return;
        input.setKeyFocusWidget(tree.box);
        if (input.getKeyFocusWidget()==tree.box) trace("editor_focused");
    }
