const MAX_PROFILES = 16

function splitCsv(value) {
  return typeof value === 'string' ? value.split(',').map(s => s.trim()).filter(Boolean) : []
}
function encodeList(list) {
  return (list || []).map(item => item === 'DELAY' ? '!1000' : item).join(',')
}
function slugProfileId(name, existingIds) {
  const base = String(name || '')
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9._-]+/g, '-')
    .replace(/^[-_.]+|[-_.]+$/g, '')
    .slice(0, 48) || 'profile'
  let candidate = base
  let suffix = 2
  while (existingIds.has(candidate)) {
    const tag = `-${suffix++}`
    candidate = `${base.slice(0, 63 - tag.length)}${tag}`
  }
  return candidate
}
function encode(state) {
  if (!state.hasProfiles) {
    return {
      AUTOLOAD_ENABLED: state.enabled,
      AUTOLOAD_LIST: encodeList(state.list),
    }
  }
  const active = state.profiles.find(p => p.id === (state.lastProfile || state.activeProfileId)) || state.profiles[0]
  return {
    AUTOLOAD_ENABLED: state.enabled,
    AUTOLOAD_LIST: active ? encodeList(active.list) : '',
    AUTOLOAD_PROFILES: state.profiles.map(p => ({
      id: p.id,
      name: p.name,
      list: encodeList(p.list),
    })),
    LAST_AUTOLOAD_PROFILE: state.lastProfile || (state.profiles[0]?.id || ''),
  }
}
function key(state) {
  return JSON.stringify(encode(state))
}

// One editor owns its draft and serial save queue. Updates publish immediately;
// a completed request drains the latest draft, including edits made during it.
export function createAutoloadEditorSession() {
  let state = {
    initialized: false,
    enabled: false,
    list: [],
    profiles: [],
    activeProfileId: null,
    lastProfile: null,
    hasProfiles: false,
    saving: false,
    error: false,
  }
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
      const hasLegacyList = typeof config?.AUTOLOAD_LIST === 'string'
      const hasProfileArray = Array.isArray(config?.AUTOLOAD_PROFILES)
      const valid = [true, false, 'true', 'false'].includes(config?.AUTOLOAD_ENABLED) &&
        (hasLegacyList || hasProfileArray)
      if (state.initialized || !valid) return
      const enabled = config.AUTOLOAD_ENABLED === true || config.AUTOLOAD_ENABLED === 'true'
      if (hasProfileArray) {
        const profiles = config.AUTOLOAD_PROFILES
          .filter(p => p && typeof p.id === 'string' && typeof p.name === 'string')
          .slice(0, MAX_PROFILES)
          .map(p => ({ id: p.id, name: p.name, list: splitCsv(p.list) }))
        const lastRaw = typeof config.LAST_AUTOLOAD_PROFILE === 'string' ? config.LAST_AUTOLOAD_PROFILE : ''
        const lastMatch = profiles.find(p => p.id === lastRaw)
        const active = lastMatch || profiles[0] || null
        state = {
          ...state,
          initialized: true,
          enabled,
          hasProfiles: true,
          profiles,
          activeProfileId: active ? active.id : null,
          lastProfile: active ? active.id : null,
          list: active ? active.list : [],
        }
      } else {
        state = {
          ...state,
          initialized: true,
          enabled,
          hasProfiles: false,
          profiles: [],
          activeProfileId: null,
          lastProfile: null,
          list: splitCsv(config.AUTOLOAD_LIST),
        }
      }
      savedKey = key(state)
      publish({})
    },
    edit(update) {
      if (!state.initialized) return
      const next = typeof update === 'function' ? update(state) : update
      let merged = { ...state, ...next }
      if (merged.hasProfiles) {
        if (merged.enabled && merged.profiles.length === 0) {
          const def = { id: 'default', name: 'Default', list: merged.list || [] }
          merged = {
            ...merged,
            profiles: [def],
            activeProfileId: def.id,
            lastProfile: def.id,
            list: def.list,
          }
        } else if (next.list !== undefined && next.profiles === undefined && merged.activeProfileId) {
          merged.profiles = merged.profiles.map(p =>
            p.id === merged.activeProfileId ? { ...p, list: next.list } : p
          )
        }
      }
      publish(merged)
      exitKey = null
      void drain()
    },
    selectProfile(profileId) {
      if (!state.initialized) return
      const target = state.profiles.find(p => p.id === profileId)
      if (!target || target.id === state.activeProfileId) return
      publish({ activeProfileId: target.id, list: target.list })
    },
    addProfile(name) {
      if (!state.initialized) return null
      const trimmed = String(name || '').trim()
      if (!trimmed || trimmed.length >= 64) return null
      let baseProfiles = state.profiles
      let lastProfile = state.lastProfile
      if (!state.hasProfiles || baseProfiles.length === 0) {
        baseProfiles = [{ id: 'default', name: 'Default', list: state.list }]
        lastProfile = 'default'
      }
      if (baseProfiles.length >= MAX_PROFILES) return null
      const existingIds = new Set(baseProfiles.map(p => p.id))
      const id = slugProfileId(trimmed, existingIds)
      const created = { id, name: trimmed, list: [] }
      publish({
        hasProfiles: true,
        profiles: [...baseProfiles, created],
        activeProfileId: id,
        lastProfile: lastProfile || id,
        list: [],
      })
      exitKey = null
      void drain()
      return created
    },
    renameProfile(profileId, newName) {
      if (!state.initialized) return false
      const trimmed = String(newName || '').trim()
      if (!trimmed || trimmed.length >= 64) return false
      if (!state.profiles.some(p => p.id === profileId)) return false
      publish({
        hasProfiles: true,
        profiles: state.profiles.map(p => p.id === profileId ? { ...p, name: trimmed } : p),
      })
      exitKey = null
      void drain()
      return true
    },
    deleteProfile(profileId) {
      if (!state.initialized) return false
      if (!state.profiles.some(p => p.id === profileId)) return false
      const remaining = state.profiles.filter(p => p.id !== profileId)
      const nextActive = state.activeProfileId === profileId
        ? (remaining[0]?.id || null)
        : state.activeProfileId
      const activeObj = remaining.find(p => p.id === nextActive) || null
      const nextLast = state.lastProfile === profileId
        ? (remaining[0]?.id || '')
        : state.lastProfile
      publish({
        hasProfiles: true,
        profiles: remaining,
        activeProfileId: nextActive,
        lastProfile: nextLast,
        list: activeObj ? activeObj.list : [],
      })
      exitKey = null
      void drain()
      return true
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
