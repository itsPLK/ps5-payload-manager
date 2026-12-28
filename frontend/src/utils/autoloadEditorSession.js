const csv = list => list.map(item => item === 'DELAY' ? '!1000' : item).join(',')
const entries = value => value.split(',').filter(Boolean)

function encode(state) {
  if (!state.persistPresets) return { AUTOLOAD_ENABLED: state.enabled, AUTOLOAD_LIST: csv(state.list) }
  return {
    AUTOLOAD_ENABLED: state.enabled,
    AUTOLOAD_PRESETS: {
      defaultId: state.defaultId,
      presets: state.presets.map(({ id, name, list }) => ({ id, name, list: csv(list) })),
    },
  }
}
function key(state) {
  return JSON.stringify(encode(state))
}

// One editor owns its draft and serial save queue. Updates publish immediately;
// a completed request drains the latest draft, including edits made during it.
export function createAutoloadEditorSession() {
  let state = { initialized: false, enabled: false, list: [], saving: false, error: false,
    presets: null, selectedId: null, defaultId: null, persistPresets: false }
  let savedKey = null, inFlight = null, exitKey = null, save
  const listeners = new Set()
  const publish = update => {
    state = { ...state, ...update }
    listeners.forEach(listener => listener())
  }
  async function drain() {
    if (!state.initialized || inFlight || key(state) === savedKey) return
    const submittedKey = key(state)
    const submitted = encode(state)
    inFlight = submittedKey
    publish({ saving: true, error: false })
    let success = false
    try { success = await save(submitted) === true } catch { /* retry remains explicit */ }
    // A failed multi-field config request can have published an earlier field.
    // Its backend state is unknown, even if the user reverted to the old draft.
    savedKey = success ? submittedKey : null
    inFlight = null
    publish({ saving: false, error: !success && key(state) === submittedKey })
    // A failed request must not discard newer edits or spin retrying itself.
    if (key(state) !== submittedKey) void drain()
  }
  return {
    getSnapshot: () => state,
    subscribe(listener) { listeners.add(listener); return () => listeners.delete(listener) },
    setSave(callback) { save = callback },
    initialize(config) {
      const valid = [true, false, 'true', 'false'].includes(config?.AUTOLOAD_ENABLED) &&
        typeof config?.AUTOLOAD_LIST === 'string'
      if (state.initialized || !valid) return
      const { AUTOLOAD_PRESETS: saved } = config
      let presets = null, defaultId = null, persistPresets = false
      if (saved && Array.isArray(saved.presets) &&
          saved.presets.every(preset => typeof preset?.id === 'string' && typeof preset?.name === 'string' && typeof preset?.list === 'string') &&
          saved.presets.some(preset => preset.id === saved.defaultId)) {
        presets = saved.presets.map(preset => ({ ...preset, list: entries(preset.list) }))
        defaultId = saved.defaultId
        persistPresets = true
      } else if (saved === null) {
        defaultId = 'default'
        presets = [{ id: defaultId, name: '', list: entries(config.AUTOLOAD_LIST) }]
      }
      state = { ...state, initialized: true, enabled: config.AUTOLOAD_ENABLED === true ||
        config.AUTOLOAD_ENABLED === 'true', presets, defaultId, selectedId: defaultId, persistPresets,
        list: presets?.find(preset => preset.id === defaultId)?.list ?? entries(config.AUTOLOAD_LIST) }
      savedKey = key(state)
      publish({})
    },
    edit(update) {
      if (!state.initialized) return
      const change = typeof update === 'function' ? update(state) : update
      const next = { ...state, ...change }
      if (next.presets && change.list) {
        next.presets = next.presets.map(preset => preset.id === next.selectedId ? { ...preset, list: change.list } : preset)
      }
      if (next.presets) next.list = next.presets.find(preset => preset.id === next.selectedId).list
      const changed = key(state) !== key(next)
      publish(next)
      if (!changed) return
      exitKey = null
      void drain()
    },
    selectPreset(id) {
      const preset = state.presets?.find(entry => entry.id === id)
      if (preset) publish({ selectedId: id, list: preset.list })
    },
    retry() { if (state.initialized) void drain() },
    flush(send) {
      if (!state.initialized) return
      const desired = key(state)
      const dirty = desired !== savedKey || (inFlight !== null && inFlight !== desired)
      if (!dirty || desired === exitKey) return
      try {
        send(JSON.stringify(encode(state)))
        // Queued exit transport is not a server acknowledgment. An older normal
        // request still drains newer edits if JavaScript remains alive.
        exitKey = desired
      } catch { /* another exit event or explicit retry can try again */ }
    },
  }
}
