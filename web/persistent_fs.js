mergeInto(LibraryManager.library, {
  $NovelTeaPersistentSync__deps: ['$FS'],
  $NovelTeaPersistentSync: {
    dirty: false,
    scheduled: false,
    inFlight: false,
    generation: 0,
    durableGeneration: 0,
    lastError: null,

    mark: function(immediate) {
      ++NovelTeaPersistentSync.generation;
      NovelTeaPersistentSync.dirty = true;
      if (immediate) NovelTeaPersistentSync.flush();
      else NovelTeaPersistentSync.schedule();
    },

    schedule: function() {
      var sync = NovelTeaPersistentSync;
      if (!sync.dirty || sync.scheduled || sync.inFlight) return;
      sync.scheduled = true;
      setTimeout(function() {
        sync.scheduled = false;
        sync.flush();
      }, 0);
    },

    flush: function() {
      var sync = NovelTeaPersistentSync;
      if (!sync.dirty || sync.inFlight) return;
      sync.inFlight = true;
      var generation = sync.generation;
      var completed = false;
      var acknowledge = function(error) {
        if (completed) return;
        completed = true;
        sync.inFlight = false;
        if (error) {
          sync.lastError = String(error);
          console.error('[web_fs] outbound persistence failed', {
            code: 'player.web_storage_sync_failed',
            message: sync.lastError,
            generation: generation,
            durableGeneration: sync.durableGeneration
          });
          // Retain dirty state. Retry on a subsequent write or explicit flush,
          // not an unbounded loop against a permanently failing browser store.
          if (sync.generation !== generation) sync.schedule();
          return;
        }
        sync.lastError = null;
        sync.durableGeneration = generation;
        sync.dirty = sync.generation !== generation;
        sync.schedule();
      };
      try {
        FS.syncfs(false, acknowledge);
      } catch (error) {
        acknowledge(error);
      }
    }
  },

  noveltea_web_mark_persistent_fs_dirty__deps: ['$NovelTeaPersistentSync'],
  noveltea_web_mark_persistent_fs_dirty: function() {
    NovelTeaPersistentSync.mark();
  },

  // 0: clean, 1: dirty or in flight, -1: last outbound attempt failed.
  noveltea_web_persistent_fs_status__deps: ['$NovelTeaPersistentSync'],
  noveltea_web_persistent_fs_status: function() {
    var sync = NovelTeaPersistentSync;
    if (sync.lastError !== null) return -1;
    return sync.dirty || sync.inFlight ? 1 : 0;
  },

  noveltea_web_sync_persistent_fs__deps: ['$NovelTeaPersistentSync'],
  noveltea_web_sync_persistent_fs: function() {
    // Explicit sync also supports legacy callers writing directly to the FS.
    NovelTeaPersistentSync.mark(true);
  }
});
