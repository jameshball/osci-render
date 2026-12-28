// osci-motion mockups: icons, and a frame driver that makes every CSS
// transition and animation deterministic, so a render at ?t=120 is the same
// picture every time.
//
// <m-icon name="move"></m-icon> draws one of the app's icons (icons.js), in
// currentColor, at the icon's size (--icon, 18 px by default).
//
// Scenarios: a page sets window.SCENARIOS = {name: [[ms, fn], ...]}. With
// ?scenario=name&t=ms the steps run in order at their times on a paused
// clock, and every animation is then shown as it stands at t. A step
// interrupting a transition starts from wherever that transition had got
// to, as in a browser. ?state=a,b adds classes to <html> first (no
// animation). Only CSS transitions, CSS animations and element.animate()
// are driven; requestAnimationFrame code would not be.
(() => {
    class MIcon extends HTMLElement {
        connectedCallback() {
            const glyph = (window.MOTION_ICONS || {})[this.getAttribute("name")];
            if (!glyph) {
                this.textContent = "?";
                console.warn("no icon", this.getAttribute("name"));
                return;
            }
            this.innerHTML = `<svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">${glyph}</svg>`;
        }
    }
    customElements.define("m-icon", MIcon);

    const params = new URLSearchParams(location.search);
    const started = new Map();
    const collect = (at) => {
        for (const animation of document.getAnimations()) {
            if (started.has(animation)) { continue; }
            animation.pause();
            started.set(animation, at);
        }
    };
    const seek = (at) => {
        for (const [animation, start] of started) {
            animation.currentTime = Math.max(0, at - start);
        }
    };
    // Every element's style worked out now, so a class added next transitions
    // from here.
    const settle = () => document.body && document.body.getBoundingClientRect() && getComputedStyle(document.body).opacity;

    async function run() {
        await document.fonts.ready;
        for (const name of (params.get("state") || "").split(",").filter(Boolean)) {
            document.documentElement.classList.add(name);
        }
        settle();
        const scenario = (window.SCENARIOS || {})[params.get("scenario")];
        const t = params.has("t") ? Number(params.get("t")) : null;
        if (scenario) {
            for (const [at, step] of scenario) {
                if (t !== null && at > t) { break; }
                seek(at);
                settle();
                step();
                settle();
                collect(at);
            }
        }
        if (t !== null) {
            collect(t);
            seek(t);
        } else {
            for (const animation of document.getAnimations()) { animation.finish(); }
        }
        settle();
        document.documentElement.dataset.ready = "true";
        document.title = "ready";
    }
    window.addEventListener("load", run);
})();
