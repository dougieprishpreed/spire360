/* NTransition over the main menu, with fade_transition_mat (its threshold is
 * the black's alpha). FadeOut (NGame.ReturnToMainMenu / GoToTimeline, 0.8 s):
 * the threshold 0 -> 1 (linear) and the SimpleTransition clear -> black
 * (Quad In) over it; then black while the run is let go and the menu made
 * (LoadMainMenu); then NMainMenu._Ready's FadeIn(2 s), 1 -> 0, Cubic In. */
#ifndef SPIRE_MENU_FADE_H
#define SPIRE_MENU_FADE_H

#include "../core/thread.h"
#include "../scene/canvas.h"
#include "../scene/node.h"
#include "../scene/tween.h"

namespace spire {

class MenuFade : public Control {
public:
    MenuFade() : phase_(IDLE), t_(0), held_(0), last_ms_(0), frames_(0), waiting_(false) {
        flags |= NF_PROCESS;
        name = "MenuFade";
        z_index = 4096;
        visible = false;
    }
    void start_out() {
        phase_ = OUT;
        t_ = 0;
        visible = true;
    }
    /* From black, once the menu has drawn in time (and its data is there:
     * set_waiting). */
    void start_in() {
        phase_ = BLACK;
        t_ = held_ = 0;
        frames_ = 0;
        last_ms_ = clock_ms();
        visible = true;
    }
    void set_waiting(bool w) { waiting_ = w; }
    bool running_out() const { return phase_ == OUT && t_ < out_time(); }
    bool out() const { return phase_ == OUT; }
    /* The pad does nothing (MouseFilter Stop) while it goes black and is. */
    bool blocks() const { return phase_ == OUT || phase_ == BLACK; }
    bool active() const { return phase_ != IDLE; }
    virtual void process(double dt) {
        if (phase_ == IDLE) return;
        double now = clock_ms(), gap = now - last_ms_;
        last_ms_ = now;
        if (phase_ == BLACK) {
            /* the menu's first draws make its pages: long frames that would
             * eat the fade (as RoomTransition's hold) */
            held_ += dt;
            bool settling = ++frames_ < 3 || Canvas::textures_waiting() || gap > 70;
            if ((waiting_ && held_ < wait_limit()) || (settling && held_ < settle_limit())) return;
            phase_ = IN;
            t_ = 0;
            return;
        }
        t_ += dt;
        if (phase_ == IN && t_ >= in_time()) {
            phase_ = IDLE;
            visible = false;
        }
    }
    virtual void draw(Canvas& canvas) {
        float a = 1;
        if (phase_ == OUT) {
            float k = clampf((float)(t_ / out_time()), 0, 1);
            a = 1 - (1 - k) * (1 - k * k);
        } else if (phase_ == IN) {
            float k = clampf((float)(t_ / in_time()), 0, 1);
            a = 1 - k * k * k;
        }
        canvas.draw_rect(Rect2(0, 0, 1920, 1080), Color(0, 0, 0, a));
    }

private:
    enum Phase { IDLE, OUT, BLACK, IN };
    static double out_time() { return 0.8; }
    static double in_time() { return 2.0; }
    static double settle_limit() { return 1.5; }
    static double wait_limit() { return 5.0; }
    Phase phase_;
    double t_, held_, last_ms_;
    int frames_;
    bool waiting_;
};

} /* namespace spire */

#endif
