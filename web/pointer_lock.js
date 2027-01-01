// Browser pointer lock for one canvas. The engine polls the status and owns the policy.
// SDL's own relative mode is not used: it asks for a lost lock again on the next press.
addToLibrary({
  $NTPointerLock: {
    // Keep in sync with RelativePointerStatus in platform.hpp.
    RELEASED: 0, PENDING: 1, ACTIVE: 2, REFUSED: 3, LOST: 4,
    status: 0,
    canvas: null,
    callback: 0,
    userData: 0,
    locked: false,
    attempt: 0,
    hasPromise: false,
    // Only one browser request or exit runs at a time, so an answer always has one meaning.
    inFlight: false,
    stale: false,
    exiting: false,
    // When the browser took the lock away, until the Escape press behind it is over.
    lostAt: null,
    swallowing: false,

    request(canvas, callback, userData) {
      const lock = NTPointerLock;
      if (lock.canvas !== canvas) {
        lock.detach();
        lock.canvas = canvas;
        for (const [target, type, listener] of lock.listeners())
          target.addEventListener(type, listener, true);
      }
      lock.release();
      lock.callback = callback;
      lock.userData = userData;
      lock.status = lock.PENDING;
      lock.resume();
    },
    release() {
      const lock = NTPointerLock;
      lock.status = lock.RELEASED;
      lock.stale = lock.inFlight;
      if (lock.locked) lock.exit();
    },
    detach() {
      const lock = NTPointerLock;
      if (!lock.canvas) return;
      if (document.pointerLockElement === lock.canvas) document.exitPointerLock();
      for (const [target, type, listener] of lock.listeners())
        target.removeEventListener(type, listener, true);
      lock.attempt++;
      lock.status = lock.RELEASED;
      lock.canvas = lock.lostAt = null;
      lock.callback = 0;
      lock.locked = lock.inFlight = lock.stale = lock.exiting = lock.swallowing = false;
    },
    listeners() {
      const lock = NTPointerLock;
      return [
        [document, 'pointerlockchange', lock.onChange],
        [document, 'pointerlockerror', lock.onError],
        [window, 'pointerdown', lock.onPointerDown],
        [window, 'keydown', lock.onKeyDown],
        [window, 'keyup', lock.onKeyUp],
        [window, 'blur', lock.onBlur],
      ];
    },

    start() {
      const lock = NTPointerLock;
      if (lock.status !== lock.PENDING || lock.inFlight || lock.exiting) return;
      lock.inFlight = true;
      const attempt = ++lock.attempt;
      let answer;
      try {
        answer = lock.canvas.requestPointerLock();
      } catch {
        lock.fail(attempt);
        return;
      }
      // Success always arrives as pointerlockchange. Older browsers report failure only by event.
      lock.hasPromise = !!(answer && answer.catch);
      if (lock.hasPromise) answer.catch(() => lock.fail(attempt));
    },
    exit() {
      NTPointerLock.exiting = true;
      document.exitPointerLock();
    },
    // Without an active gesture the request stays armed for the next one.
    resume() {
      if (navigator.userActivation && navigator.userActivation.isActive) NTPointerLock.start();
    },
    fail(attempt) {
      const lock = NTPointerLock;
      if (!lock.inFlight || attempt !== lock.attempt) return;
      const stale = lock.stale;
      lock.inFlight = lock.stale = false;
      if (stale) lock.resume();
      else if (lock.status === lock.PENDING) lock.status = lock.REFUSED;
    },

    onError() {
      if (!NTPointerLock.hasPromise) NTPointerLock.fail(NTPointerLock.attempt);
    },
    onChange(event) {
      const lock = NTPointerLock;
      const locked = document.pointerLockElement === lock.canvas;
      if (locked !== lock.locked) {
        lock.locked = locked;
        if (lock.callback) {{{ makeDynCall('vip', 'lock.callback') }}}(locked ? 1 : 0, lock.userData);
      }
      if (locked) {
        const wanted = lock.status === lock.PENDING && !lock.stale;
        lock.inFlight = lock.stale = false;
        if (wanted) lock.status = lock.ACTIVE;
        else if (lock.status !== lock.ACTIVE) lock.exit();
        return;
      }
      if (lock.exiting) {
        lock.exiting = false;
        lock.resume();
      } else if (lock.status === lock.ACTIVE) {
        lock.status = lock.LOST;
        lock.lostAt = event.timeStamp;
      } else if (lock.inFlight) {
        // Granted and taken away again before the first notice.
        lock.fail(lock.attempt);
      }
    },

    onPointerDown(event) {
      if (event.pointerType === 'mouse' && event.target === NTPointerLock.canvas)
        NTPointerLock.gesture();
    },
    gesture() {
      if (!navigator.userActivation || navigator.userActivation.isActive) NTPointerLock.start();
    },
    onKeyDown(event) {
      const lock = NTPointerLock;
      if (event.key !== 'Escape') {
        if (!event.repeat) lock.gesture();
        return;
      }
      if (lock.lostAt === null) return;
      // Browsers differ on whether the unlocking Escape reaches the page. Holding it can also
      // deliver only its repeats, which SDL would take for a new press.
      if (event.repeat || event.timeStamp - lock.lostAt < 100) {
        lock.swallowing = true;
        event.preventDefault();
        event.stopImmediatePropagation();
      } else {
        lock.lostAt = null;
        lock.swallowing = false;
      }
    },
    onKeyUp(event) {
      const lock = NTPointerLock;
      if (event.key !== 'Escape') return;
      if (lock.swallowing) event.stopImmediatePropagation();
      lock.lostAt = null;
      lock.swallowing = false;
    },
    onBlur() {
      NTPointerLock.lostAt = null;
      NTPointerLock.swallowing = false;
    },
  },

  noveltea_web_pointer_lock_supported__deps: ['$UTF8ToString'],
  noveltea_web_pointer_lock_supported(selector) {
    const canvas = document.querySelector(UTF8ToString(selector));
    return canvas && canvas.requestPointerLock ? 1 : 0;
  },
  noveltea_web_pointer_lock_request__deps: ['$NTPointerLock', '$UTF8ToString'],
  noveltea_web_pointer_lock_request(selector, callback, userData) {
    NTPointerLock.request(document.querySelector(UTF8ToString(selector)), callback, userData);
  },
  noveltea_web_pointer_lock_release__deps: ['$NTPointerLock'],
  noveltea_web_pointer_lock_release() { NTPointerLock.release(); },
  noveltea_web_pointer_lock_detach__deps: ['$NTPointerLock'],
  noveltea_web_pointer_lock_detach() { NTPointerLock.detach(); },
  noveltea_web_pointer_lock_status__deps: ['$NTPointerLock'],
  noveltea_web_pointer_lock_status() { return NTPointerLock.status; },
});
