#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>

using namespace geode::prelude;

class $modify(MyEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) {
            return false;
        }

        auto spr = ButtonSprite::create("Count", "goldFont.fnt", "GJ_button_01.png", 0.8f);
        spr->setScale(0.55f);

        auto btn = CCMenuItemSpriteExtra::create(
            spr,
            this,
            menu_selector(MyEditorUI::onCountSelected)
        );
        btn->setID("count-selected-btn"_spr);

        if (auto menu = this->getChildByID("editor-buttons-menu")) {
            menu->addChild(btn);
            menu->updateLayout();
        }

        return true;
    }

    void onCountSelected(CCObject*) {
        auto selected = this->getSelectedObjects();
        unsigned int count = selected ? selected->count() : 0;

        Notification::create(
            fmt::format("Selected objects: {}", count),
            NotificationIcon::Info
        )->show();
    }
};
