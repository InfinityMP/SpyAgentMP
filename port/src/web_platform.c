/**
 * Browser (Emscripten) platform glue. Compiled into every build, but empty
 * outside __EMSCRIPTEN__ (port/src/*.c is globbed).
 *
 * portWebYield(ms): hand control back to the browser. The game owns its main
 * loop (boss.c), so the browser build links with -sASYNCIFY and every pump
 * (pcsched.c portPumpEvents) unwinds to the event loop here: that is when the
 * WebGL frame is presented and input/audio callbacks run.
 *  - ms >= 1: a timer sleep (emscripten_sleep / setTimeout).
 *  - ms < 1:  a MessageChannel round trip, which yields without the 4 ms
 *    clamp browsers put on repeatedly nested setTimeout(0).
 */
#ifdef __EMSCRIPTEN__
#include <emscripten.h>

EM_ASYNC_JS(void, portWebYieldNow, (void), {
    if (!Module.gempYield) {
        const ch = new MessageChannel();
        const q = [];
        ch.port1.onmessage = () => { const r = q.shift(); if (r) r(); };
        Module.gempYield = (r) => { q.push(r); ch.port2.postMessage(0); };
    }
    await new Promise((r) => Module.gempYield(r));
});

/* A hidden tab gets about one timer per second, which in an online match
 * (lockstep) would slow every player to that pace. MessageChannel tasks are
 * not throttled, so a hidden page waits out its time with those instead. */
EM_JS(int, portWebHidden, (void), {
    return (typeof document !== 'undefined' && document.hidden) ? 1 : 0;
});

void portWebYield(double ms)
{
    if (ms >= 1.0 && portWebHidden())
    {
        const double until = emscripten_get_now() + ms;
        do
        {
            portWebYieldNow();
        } while (emscripten_get_now() < until);
    }
    else if (ms >= 1.0)
    {
        emscripten_sleep((unsigned int) ms);
    }
    else
    {
        portWebYieldNow();
    }
}
#endif
