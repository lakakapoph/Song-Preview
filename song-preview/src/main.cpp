#include <Geode/Geode.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/ui/TextInput.hpp>

using namespace geode::prelude;

static constexpr float WAVE_W = 380.f;
static constexpr float WAVE_H = 90.f;
static constexpr int BARS = 190;

static std::string formatTime(float s) {
    int min = static_cast<int>(s) / 60;
    return fmt::format("{}:{:05.2f}", min, s - min * 60);
}

static std::string songPath(GJGameLevel* level) {
    if (level->m_songID > 0) {
        return std::string(MusicDownloadManager::sharedState()->pathForSong(level->m_songID));
    }
    std::string name = LevelTools::getAudioFileName(level->m_audioTrack);
    std::string full = CCFileUtils::sharedFileUtils()->fullPathForFilename(name.c_str(), false);
#ifdef GEODE_IS_ANDROID
    if (full.starts_with("assets/")) full = "file:///android_asset/" + full.substr(7);
#endif
    return full;
}

class SongPopup : public Popup {
protected:
    LevelEditorLayer* m_editor = nullptr;
    FMOD::Sound* m_sound = nullptr;
    FMOD::Channel* m_channel = nullptr;
    CCNode* m_wave = nullptr;
    CCLayerColor* m_playhead = nullptr;
    CCLayerColor* m_startMark = nullptr;
    CCLabelBMFont* m_timeLabel = nullptr;
    CCLabelBMFont* m_startLabel = nullptr;
    TextInput* m_input = nullptr;
    std::vector<float> m_peaks;
    float m_length = 0.f;
    float m_position = 0.f;
    bool m_dragging = false;

    bool init(LevelEditorLayer* editor) {
        if (!Popup::init(420.f, 260.f)) return false;
        m_editor = editor;
        this->setTitle("Preview de la cancion");

        if (!this->loadSong()) {
            auto error = CCLabelBMFont::create(
                "No se pudo abrir la cancion.\nEsta descargada?", "bigFont.fnt");
            error->setScale(.5f);
            error->setPosition(m_size / 2);
            m_mainLayer->addChild(error);
            return true;
        }

        m_wave = CCNode::create();
        m_wave->setContentSize({WAVE_W, WAVE_H});
        m_wave->setPosition({(m_size.width - WAVE_W) / 2, 130.f});
        m_mainLayer->addChild(m_wave);

        auto draw = CCDrawNode::create();
        float step = WAVE_W / BARS;
        ccColor4F color = {0.3f, 0.85f, 1.f, 1.f};
        for (int i = 0; i < BARS; i++) {
            float h = std::max(1.f, m_peaks[i] * WAVE_H);
            float x = i * step;
            float y = (WAVE_H - h) / 2;
            CCPoint quad[4] = {
                {x, y}, {x + step * .7f, y}, {x + step * .7f, y + h}, {x, y + h}
            };
            draw->drawPolygon(quad, 4, color, 0.f, color);
        }
        m_wave->addChild(draw);

        m_startMark = CCLayerColor::create({0, 255, 0, 255}, 2.f, WAVE_H + 8.f);
        m_wave->addChild(m_startMark);
        m_playhead = CCLayerColor::create({255, 255, 255, 255}, 1.5f, WAVE_H + 8.f);
        m_wave->addChild(m_playhead);

        m_timeLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_timeLabel->setScale(.45f);
        m_timeLabel->setPosition({m_size.width / 2, 115.f});
        m_mainLayer->addChild(m_timeLabel);

        m_startLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_startLabel->setScale(.55f);
        m_startLabel->setPosition({m_size.width / 2, 97.f});
        m_mainLayer->addChild(m_startLabel);

        this->addButton("-5s", {90.f, 68.f}, menu_selector(SongPopup::onBack));
        this->addButton("Play / Pausa", {210.f, 68.f}, menu_selector(SongPopup::onPlay));
        this->addButton("+5s", {330.f, 68.f}, menu_selector(SongPopup::onForward));

        m_input = TextInput::create(80.f, "Segundos");
        m_input->setCommonFilter(CommonFilter::Float);
        m_input->setPosition({80.f, 28.f});
        m_mainLayer->addChild(m_input);

        this->addButton("Ir", {145.f, 28.f}, menu_selector(SongPopup::onGoTo));
        this->addButton("Empezar aca", {285.f, 28.f}, menu_selector(SongPopup::onSetStart));

        this->seek(m_editor->m_levelSettings->m_songOffset);
        this->refreshStart();
        this->scheduleUpdate();
        return true;
    }

    void addButton(char const* text, CCPoint pos, SEL_MenuHandler callback) {
        auto sprite = ButtonSprite::create(text);
        sprite->setScale(.65f);
        auto button = CCMenuItemSpriteExtra::create(sprite, this, callback);
        button->setPosition(pos);
        m_buttonMenu->addChild(button);
    }

    // Abre el audio y calcula la altura de cada barra
    bool loadSong() {
        auto system = FMODAudioEngine::sharedEngine()->m_system;
        auto path = songPath(m_editor->m_level);
        if (system->createSound(path.c_str(), FMOD_CREATESAMPLE | FMOD_ACCURATETIME,
                nullptr, &m_sound) != FMOD_OK) return false;

        unsigned int ms = 0, bytes = 0;
        m_sound->getLength(&ms, FMOD_TIMEUNIT_MS);
        m_sound->getLength(&bytes, FMOD_TIMEUNIT_PCMBYTES);
        m_length = ms / 1000.f;
        if (m_length <= 0.f) return false;

        FMOD_SOUND_FORMAT format;
        m_sound->getFormat(nullptr, &format, nullptr, nullptr);
        m_peaks.assign(BARS, 0.f);

        void* p1 = nullptr;
        void* p2 = nullptr;
        unsigned int l1 = 0, l2 = 0;
        if (m_sound->lock(0, bytes, &p1, &p2, &l1, &l2) == FMOD_OK) {
            auto fill = [this](auto const* data, size_t count, float max) {
                for (size_t i = 0; i < count; i++) {
                    size_t bar = static_cast<uint64_t>(i) * BARS / count;
                    float v = std::abs(static_cast<float>(data[i])) / max;
                    m_peaks[bar] = std::max(m_peaks[bar], std::min(v, 1.f));
                }
            };
            if (format == FMOD_SOUND_FORMAT_PCM16) {
                fill(static_cast<int16_t*>(p1), l1 / 2, 32768.f);
            }
            else if (format == FMOD_SOUND_FORMAT_PCMFLOAT) {
                fill(static_cast<float*>(p1), l1 / 4, 1.f);
            }
            m_sound->unlock(p1, p2, l1, l2);
        }
        return true;
    }

    bool isPlaying() {
        bool playing = false, paused = false;
        if (!m_channel || m_channel->isPlaying(&playing) != FMOD_OK) return false;
        m_channel->getPaused(&paused);
        return playing && !paused;
    }

    void stopSong() {
        if (m_channel) m_channel->stop();
        m_channel = nullptr;
    }

    void seek(float seconds) {
        m_position = std::clamp(seconds, 0.f, std::max(0.f, m_length - .05f));
        if (m_channel) {
            auto ms = static_cast<unsigned int>(m_position * 1000);
            if (m_channel->setPosition(ms, FMOD_TIMEUNIT_MS) != FMOD_OK) m_channel = nullptr;
        }
        this->refreshPlayhead();
    }

    void refreshPlayhead() {
        m_playhead->setPosition({m_position / m_length * WAVE_W, -4.f});
        auto text = formatTime(m_position) + " / " + formatTime(m_length);
        m_timeLabel->setString(text.c_str());
    }

    void refreshStart() {
        float start = m_editor->m_levelSettings->m_songOffset;
        m_startMark->setPosition({std::clamp(start / m_length, 0.f, 1.f) * WAVE_W, -4.f});
        auto text = "Inicio del nivel: " + formatTime(start);
        m_startLabel->setString(text.c_str());
    }

    void onPlay(CCObject*) {
        if (this->isPlaying()) {
            m_channel->setPaused(true);
            return;
        }
        bool alive = false;
        if (!m_channel || m_channel->isPlaying(&alive) != FMOD_OK || !alive) {
            auto engine = FMODAudioEngine::sharedEngine();
            if (engine->m_system->playSound(m_sound, nullptr, true, &m_channel) != FMOD_OK) return;
            m_channel->setVolume(engine->m_musicVolume);
            this->seek(m_position);
        }
        if (m_channel) m_channel->setPaused(false);
    }

    void onBack(CCObject*) { this->seek(m_position - 5.f); }
    void onForward(CCObject*) { this->seek(m_position + 5.f); }

    void onGoTo(CCObject*) {
        auto result = numFromString<float>(m_input->getString());
        if (result.isOk()) this->seek(result.unwrap());
    }

    void onSetStart(CCObject*) {
        m_editor->m_levelSettings->m_songOffset = m_position;
        this->refreshStart();
    }

    void update(float) override {
        if (m_dragging || !this->isPlaying()) return;
        unsigned int ms = 0;
        m_channel->getPosition(&ms, FMOD_TIMEUNIT_MS);
        m_position = ms / 1000.f;
        this->refreshPlayhead();
    }

    void seekToTouch(CCTouch* touch) {
        float x = m_wave->convertToNodeSpace(touch->getLocation()).x;
        this->seek(std::clamp(x / WAVE_W, 0.f, 1.f) * m_length);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (m_wave) {
            auto p = m_wave->convertToNodeSpace(touch->getLocation());
            if (p.x >= 0 && p.x <= WAVE_W && p.y >= 0 && p.y <= WAVE_H) {
                m_dragging = true;
                this->seekToTouch(touch);
                return true;
            }
        }
        return Popup::ccTouchBegan(touch, event);
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        if (m_dragging) this->seekToTouch(touch);
        else Popup::ccTouchMoved(touch, event);
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (m_dragging) m_dragging = false;
        else Popup::ccTouchEnded(touch, event);
    }

    void ccTouchCancelled(CCTouch* touch, CCEvent* event) override {
        m_dragging = false;
        Popup::ccTouchCancelled(touch, event);
    }

    void onClose(CCObject* sender) override {
        this->stopSong();
        Popup::onClose(sender);
    }

public:
    ~SongPopup() override {
        this->stopSong();
        if (m_sound) m_sound->release();
    }

    static SongPopup* create(LevelEditorLayer* editor) {
        auto popup = new SongPopup();
        if (popup->init(editor)) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }
};

class $modify(SongPauseLayer, EditorPauseLayer) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorPauseLayer::init(editor)) return false;

        auto sprite = ButtonSprite::create("Cancion");
        sprite->setScale(.6f);
        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(SongPauseLayer::onSongPreview));
        button->setID("song-preview-button"_spr);

        auto menu = CCMenu::create();
        menu->setID("song-preview-menu"_spr);
        auto size = CCDirector::sharedDirector()->getWinSize();
        menu->setPosition({size.width / 2, 25.f});
        menu->addChild(button);
        this->addChild(menu, 10);
        return true;
    }

    void onSongPreview(CCObject*) {
        if (auto popup = SongPopup::create(m_editorLayer)) popup->show();
    }
};
