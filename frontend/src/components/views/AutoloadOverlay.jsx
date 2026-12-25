import React, { useState, useEffect, useRef } from 'react'
import { CheckCircle2, AlertTriangle, Loader2, Zap, Play, Layers } from 'lucide-react'
import { useTranslation } from 'react-i18next'
import { cn, parsePayloadName } from '../../utils/helpers'
import { useRepository } from '../../contexts/RepositoryContext'
import PayloadName from '../ui/PayloadName'
import PayloadIcon from '../ui/PayloadIcon'
import { autoloadPhase, autoloadSequenceItems, autoloadDisplay, autoloadDelayDisplay } from '../../utils/autoloadProgress'

function useRemainingTime(sampleMs, key, running) {
  const [clock, setClock] = useState({ key, ms: sampleMs })
  if (clock.key !== key) setClock({ key, ms: sampleMs })
  const remaining = clock.key === key ? Math.min(clock.ms, sampleMs) : sampleMs
  useEffect(() => {
    if (!running) return
    let previous = performance.now(), frame, active = true
    const animate = time => {
      if (!active) return
      const delta = Math.max(0, time - previous)
      previous = time
      setClock(value => ({ key, ms: Math.max(0, Math.min(value.ms, sampleMs) - delta) }))
      frame = requestAnimationFrame(animate)
    }
    frame = requestAnimationFrame(animate)
    return () => { active = false; cancelAnimationFrame(frame) }
  }, [sampleMs, key, running])
  return remaining
}

const AutoloadOverlay = ({ status, items = [], itemsLoading = false, onCancel, onFinish, onSelectProfile, isPS5, autoReturn = false }) => {
  const { t } = useTranslation()
  const repository = useRepository()
  const metadataLoading = itemsLoading || repository?.repoData === null || repository?.loading
  const phase = autoloadPhase(status)
  const isSelecting = phase === 'selecting'
  const isCountdown = phase === 'waiting' || phase === 'countdown'
  const isExecuting = phase === 'executing'
  const isDone = phase === 'done'
  const profiles = Array.isArray(status.profiles) ? status.profiles : []
  const [submittingProfileId, setSubmittingProfileId] = useState(null)
  const defaultButtonRef = useRef(null)

  useEffect(() => {
    if (!isSelecting) return
    const el = defaultButtonRef.current
    if (!el) return
    el.focus()
    const frame = requestAnimationFrame(() => el.focus())
    return () => cancelAnimationFrame(frame)
  }, [isSelecting, status.active_profile])
  const entries = autoloadSequenceItems(status)
  const { entry_index: entryIndex, current, done: completed, list } = status
  const listRef = useRef(null)
  const { total, done, progress, delayMs, remainingMs } = autoloadDisplay(status, entries.filter(entry => !entry.isDelay).length)
  const displayedMs = useRemainingTime(remainingMs, phase, phase === 'countdown')
  const entryDelay = autoloadDelayDisplay(status)
  const delayRemaining = useRemainingTime(entryDelay.remainingMs, `${phase}:${status.entry_index}`, isExecuting && status.current === 'DELAY')
  const delayProgress = entryDelay.durationMs ? Math.max(0, Math.min(1, 1 - delayRemaining / entryDelay.durationMs)) : 1
  const ringProgress = isCountdown ? (delayMs ? displayedMs / delayMs : 0) : progress
  const hasIssues = status.failed > 0 || status.skipped > 0

  useEffect(() => {
    if (!autoReturn || !isDone || hasIssues) return
    const timer = setTimeout(onFinish, 3000)
    return () => clearTimeout(timer)
  }, [autoReturn, isDone, hasIssues, onFinish])

  useEffect(() => {
    const scroller = listRef.current
    if (!scroller || (phase !== 'executing' && phase !== 'done')) return
    const processedRows = scroller.querySelectorAll('[data-processed="true"]')
    const row = phase === 'done' ? scroller.lastElementChild
      : scroller.querySelector('[data-active="true"]')
        || (Number.isInteger(entryIndex) && entryIndex >= 0 ? scroller.querySelector(`[data-sequence-index="${entryIndex}"]`) : null)
        || processedRows[processedRows.length - 1]
    if (!row) return
    const containerRect = scroller.getBoundingClientRect(), rowRect = row.getBoundingClientRect()
    scroller.scrollTop += rowRect.top - containerRect.top - (scroller.clientHeight - rowRect.height) / 2
  }, [entryIndex, current, completed, phase, list, metadataLoading, items])

  const metadata = token => {
    const item = items.find(item => item.slot === token || item.path === token || item.filename === token)
    const filename = item?.filename || token
    const parsed = parsePayloadName(item?.filename || token.replace(/^repo\/(.+)@[a-f0-9]{8}$/i, '$1'))
    const repo = item?.source_url && item?.id
      ? repository?.getRepoEntry(item.source_url, item.id) || repository?.findRepoEntryById(item.id)
      : repository?.findRepoEntryByFilename(filename)
    return {
      name: repo?.name || item?.name || parsed.displayName,
      version: item?.version || repo?.version || parsed.version,
      author: repo?.author || item?.author,
      icon: repo?.icon,
      filename,
    }
  }

  if (isSelecting) {
    const activeId = profiles.some(p => p.id === status.active_profile)
      ? status.active_profile
      : (profiles[0]?.id || null)
    const defaultProfile = profiles.find(p => p.id === activeId) || profiles[0] || null
    const otherProfiles = defaultProfile ? profiles.filter(p => p.id !== defaultProfile.id) : []

    const handleChooseProfile = async (profileId) => {
      if (submittingProfileId) return
      setSubmittingProfileId(profileId)
      try {
        await onSelectProfile?.(profileId)
      } finally {
        setSubmittingProfileId(null)
      }
    }

    const renderProfileCard = (profile, isDefault) => {
      const isBusy = submittingProfileId === profile.id
      const tokens = typeof profile.list === 'string'
        ? profile.list.split(',').map(s => s.trim()).filter(Boolean)
        : []
      const payloadTokens = tokens.filter(tok => !/^!\d+$/.test(tok))

      const sequenceChips = tokens.length > 0 && (
        <div className="flex flex-wrap items-center gap-1.5">
          {tokens.map((tok, idx) => {
            const isDelayTok = /^!\d+$/.test(tok)
            const label = isDelayTok
              ? `${Number(tok.slice(1)) / 1000}s`
              : metadata(tok).name
            return (
              <span
                key={`${profile.id}-${idx}-${tok}`}
                className={cn(
                  'px-2 py-0.5 rounded-lg text-xs font-semibold truncate max-w-[200px]',
                  isDelayTok
                    ? 'bg-ps-blue/15 text-ps-blue border border-ps-blue/25'
                    : 'bg-white/5 text-zinc-300 border border-white/10'
                )}
              >
                {label}
              </span>
            )
          })}
        </div>
      )

      if (isDefault) {
        return (
          <button
            key={profile.id}
            ref={defaultButtonRef}
            type="button"
            autoFocus
            disabled={Boolean(submittingProfileId)}
            onClick={() => handleChooseProfile(profile.id)}
            className={cn(
              'group glass-card rounded-ps-2xl border text-left transition-all flex flex-col justify-between gap-2.5 focus:outline-none w-full',
              'px-5 py-4 md:py-5 border-ps-blue bg-ps-blue/15 ring-2 ring-ps-blue/50 hover:bg-ps-blue/20 focus:ring-4 focus:ring-ps-blue/70',
              submittingProfileId && !isBusy ? 'opacity-50' : ''
            )}
          >
            <div className="flex items-center justify-between gap-3 w-full">
              <div className="min-w-0 flex-1 flex flex-wrap items-center gap-x-3 gap-y-1">
                <span className="font-extrabold text-white truncate text-xl md:text-2xl">
                  {profile.name}
                </span>
                <span className="px-2.5 py-0.5 rounded-full text-[11px] font-bold uppercase tracking-wider bg-ps-blue text-white shrink-0">
                  {t('autoload_overlay.last_used', 'Last Used')}
                </span>
                <span className="text-xs md:text-sm text-zinc-400 font-medium shrink-0">
                  {payloadTokens.length === 0
                    ? t('autoload.sequence_empty', 'Sequence Empty')
                    : t('storage_hub.payload_count', { count: payloadTokens.length })}
                </span>
              </div>
              <div className="w-10 h-10 rounded-xl flex items-center justify-center shrink-0 transition-all bg-ps-blue text-white">
                {isBusy ? <Loader2 className="w-5 h-5 animate-spin" /> : <Play className="w-5 h-5 fill-current" />}
              </div>
            </div>
            {sequenceChips}
          </button>
        )
      }

      return (
        <button
          key={profile.id}
          type="button"
          disabled={Boolean(submittingProfileId)}
          onClick={() => handleChooseProfile(profile.id)}
          className={cn(
            'group glass-card rounded-ps-xl border text-left transition-all focus:outline-none w-full',
            'px-4 py-3 border-white/10 bg-white/[0.03] hover:border-ps-blue/70 hover:bg-ps-blue/10 focus:border-ps-blue focus:ring-2 focus:ring-ps-blue/50',
            'flex justify-between gap-3',
            isPS5 ? 'flex-row items-center' : 'flex-col sm:flex-row sm:items-center',
            submittingProfileId && !isBusy ? 'opacity-50' : ''
          )}
        >
          <div className={cn(
            'min-w-0 shrink-0 flex items-baseline gap-2.5',
            isPS5 ? 'w-[220px] flex-col gap-0.5' : 'sm:w-[200px] md:w-[220px] sm:flex-col sm:gap-0.5'
          )}>
            <span className="font-bold text-white truncate text-base md:text-lg max-w-full">
              {profile.name}
            </span>
            <span className="text-xs text-zinc-400 font-medium shrink-0">
              {payloadTokens.length === 0
                ? t('autoload.sequence_empty', 'Sequence Empty')
                : t('storage_hub.payload_count', { count: payloadTokens.length })}
            </span>
          </div>
          <div className="flex-1 min-w-0">
            {sequenceChips}
          </div>
          <div className={cn(
            'w-9 h-9 rounded-xl flex items-center justify-center shrink-0 transition-all bg-white/10 text-zinc-300 group-hover:bg-ps-blue group-hover:text-white group-focus:bg-ps-blue group-focus:text-white',
            !isPS5 && 'self-end sm:self-center'
          )}>
            {isBusy ? <Loader2 className="w-4 h-4 animate-spin" /> : <Play className="w-4 h-4 fill-current" />}
          </div>
        </button>
      )
    }

    return (
      <div className="fixed inset-0 bg-[#08080a] z-[9999] px-4 sm:px-6 md:px-10 py-4 md:py-6 overflow-y-auto custom-scrollbar">
        <div
          className={cn(
            'mx-auto w-full max-w-[920px] flex flex-col items-center',
            isPS5 ? 'h-full justify-start' : 'min-h-full md:h-full justify-center md:justify-start'
          )}
          style={isPS5 ? { height: '100%' } : undefined}
        >
          <div
            className={cn(
              'w-full flex flex-col items-center justify-end text-center pb-3 md:pb-4 gap-2',
              !isPS5 && 'md:flex-1'
            )}
            style={isPS5 ? { flex: '1 1 0px', justifyContent: 'flex-end', minHeight: 'calc(50% - 56px)' } : undefined}
          >
            <div className="flex items-center justify-center gap-2.5">
              <div className="inline-flex items-center justify-center w-9 h-9 md:w-10 md:h-10 rounded-xl bg-ps-blue/15 border border-ps-blue/30 text-ps-blue shrink-0">
                <Layers className="w-5 h-5" />
              </div>
              <h2 className="text-xl sm:text-2xl md:text-3xl font-black text-white tracking-tight">
                {t('autoload_overlay.select_title_1', 'Select Autoload')}{' '}
                <span className="text-ps-blue">{t('autoload_overlay.select_title_2', 'Profile')}</span>
              </h2>
            </div>
            <p className="text-xs md:text-sm text-zinc-400 max-w-xl mx-auto">
              {t('autoload_overlay.select_subtitle', 'Choose which payload sequence to launch. Your last used profile is pre-selected.')}
            </p>
            <div className="pt-1">
              <button
                type="button"
                onClick={onCancel}
                className="px-6 py-2 rounded-xl text-sm md:text-base font-bold border bg-white/5 border-white/10 text-zinc-300 hover:bg-red-600 hover:border-red-600 hover:text-white focus:bg-red-600 focus:border-red-600 focus:text-white focus:outline-none transition-colors"
              >
                {t('autoload_overlay.abort_btn', 'Abort Autoload')}
              </button>
            </div>
          </div>

          {defaultProfile && (
            <div className="shrink-0 w-full" style={{ flexShrink: 0 }}>
              {renderProfileCard(defaultProfile, true)}
            </div>
          )}

          <div
            className={cn(
              'w-full flex flex-col items-center justify-start pt-3 md:pt-4 pb-4 md:pb-6 gap-2.5',
              !isPS5 && 'md:flex-1'
            )}
            style={isPS5 ? { flex: '1 1 0px', justifyContent: 'flex-start' } : undefined}
          >
            {otherProfiles.map(profile => renderProfileCard(profile, false))}
          </div>
        </div>
      </div>
    )
  }

  return (
    <div className="fixed inset-0 bg-[#08080a] z-[9999] px-5 md:px-10 py-2 overflow-y-auto custom-scrollbar">
      <div className="mx-auto w-full max-w-[1400px] min-h-full flex flex-col justify-center">
        <div className={cn('grid grid-cols-1 gap-8 items-center lg:grid-cols-2', isPS5 ? 'grid-cols-[minmax(0,2fr)_minmax(0,3fr)]' : 'md:grid-cols-[minmax(0,2fr)_minmax(0,3fr)]')}>
          <div className="flex flex-col items-center space-y-6 md:space-y-8 w-full min-w-0 max-w-[560px] justify-self-center">
            <div className="text-center space-y-2">
              {status.active_profile_name && profiles.length > 1 && (
                <div className="inline-flex items-center gap-1.5 px-3 py-1 rounded-full bg-ps-blue/15 border border-ps-blue/30 text-ps-blue text-xs font-bold uppercase tracking-wider mb-1">
                  <Layers className="w-3.5 h-3.5" />
                  <span>{status.active_profile_name}</span>
                </div>
              )}
              <h2 className="text-2xl md:text-4xl font-bold text-white">
                {isDone ? `${t('autoload_overlay.done_title_1', 'Autoload')} ${t('autoload_overlay.done_title_2', 'Done')}`
                  : isExecuting ? t('autoload_overlay.executing', 'Executing') : t('autoload_overlay.autoloading', 'Autoloading')}
              </h2>
              <p className="text-sm md:text-base text-zinc-400">
                {isDone ? (!hasIssues ? t('autoload_overlay.all_loaded', 'All payloads loaded') : null)
                  : isCountdown ? t('autoload_overlay.waiting', 'Waiting for manual abort...') : t('autoload_overlay.loading', 'Loading Payloads...')}
              </p>
            </div>
            {isDone ? (
              <div className={cn('w-40 h-40 md:w-64 md:h-64 rounded-full flex items-center justify-center border', hasIssues ? 'bg-amber-500/10 border-amber-500/20 text-amber-400' : 'bg-emerald-500/10 border-emerald-500/20 text-emerald-400')}>
                {hasIssues ? <AlertTriangle className="w-20 h-20 md:w-32 md:h-32" /> : <CheckCircle2 className="w-20 h-20 md:w-32 md:h-32" />}
              </div>
            ) : (
              <div className="relative h-44 w-44 md:h-64 md:w-64 lg:h-80 lg:w-80 flex items-center justify-center">
                <svg viewBox="0 0 224 224" className="absolute inset-0 w-full h-full -rotate-90" aria-hidden="true">
                  <circle cx="112" cy="112" r="100" fill="none" stroke="currentColor" strokeWidth="6" className="text-white/5" />
                  <circle cx="112" cy="112" r="100" fill="none" stroke="currentColor" strokeWidth="6" strokeDasharray="628"
                    strokeDashoffset={628 - 628 * ringProgress} className="text-ps-blue" />
                </svg>
                <span className={cn('font-bold text-white tabular-nums leading-none', isCountdown ? 'text-8xl lg:text-9xl' : 'text-6xl md:text-7xl lg:text-8xl')}>
                  {isCountdown ? Math.ceil(displayedMs / 1000) : `${Math.round(progress * 100)}%`}
                </span>
              </div>
            )}
            {isDone && hasIssues && (
              <div className="flex flex-wrap justify-center gap-3 text-sm">
                <span className="text-emerald-400">{t('autoload_overlay.success', 'Success')}: {status.successful || 0}</span>
                {status.failed > 0 && <span className="text-red-400">{t('autoload_overlay.failed', 'Failed')}: {status.failed}</span>}
                {status.skipped > 0 && <span className="text-zinc-400">{t('autoload_overlay.skipped', 'Skipped')}: {status.skipped}</span>}
              </div>
            )}
            <button onClick={isDone ? onFinish : onCancel} autoFocus={!isDone}
              className={cn('w-full py-4 md:py-5 px-4 rounded-2xl text-lg md:text-xl font-bold border transition-colors', isDone ? 'bg-ps-blue border-ps-blue text-white hover:bg-[#007acc]' : 'bg-white/5 border-white/10 text-white hover:bg-red-600 hover:border-red-600')}>
              {isDone ? t('autoload_overlay.return_btn', 'Return to Dashboard') : t('autoload_overlay.abort_btn', 'Abort Autoload')}
            </button>
          </div>

          <div className="min-w-0 w-full glass-panel px-4 md:px-5 py-3 rounded-ps-3xl border border-white/10">
            <div className="flex items-center justify-between mb-4 space-x-3">
              <h3 className="text-lg md:text-xl font-bold text-white">{t('autoload_overlay.payload_list', 'Payload List')}</h3>
              <span className="bg-white/10 px-3 py-1 rounded-full text-zinc-300 font-bold text-xs tabular-nums">{done} / {total}</span>
            </div>
            <div ref={listRef} className={cn('space-y-2.5 overflow-y-auto custom-scrollbar pr-1', isPS5 ? 'h-[calc(100vh-88px)]' : 'h-[360px] md:h-[calc(100vh-88px)]')}>
              {entries.map(entry => {
                const { token, index, isDelay, active, processed, failed, skipped } = entry
                const outcomeLabel = failed ? t('autoload_overlay.failed', 'Failed') : skipped ? t('autoload_overlay.skipped', 'Skipped') : null
                if (isDelay) {
                  const fill = processed ? 1 : active ? delayProgress : 0
                  return <div key={`${index}:${token}`} data-active={active} data-processed={processed} data-sequence-index={index} data-delay-index={index}
                    className={cn('relative px-3 py-2.5 min-h-[44px] rounded-xl border overflow-hidden', active ? 'border-ps-blue/40 bg-ps-blue/5' : 'border-white/5 bg-white/[0.02]')}>
                    <div data-delay-fill className={cn('absolute inset-y-0 left-0 pointer-events-none', processed ? 'bg-emerald-500/10' : 'bg-ps-blue/20')} style={{ width: `${fill * 100}%` }} />
                    <div className="relative flex items-center justify-between space-x-3 text-sm">
                      <div className="flex items-center space-x-2.5 min-w-0">
                        <span className="text-zinc-600 text-xs tabular-nums">{index + 1}</span>
                        <Zap className={cn('w-4 h-4 shrink-0', active ? 'text-ps-blue' : 'text-zinc-500')} />
                        <span className={cn('font-medium truncate', active ? 'text-white' : 'text-zinc-400')}>{t('autoload.delay_item', 'Delay ({{seconds}}s)', { seconds: entry.durationMs / 1000 })}</span>
                      </div>
                      {active ? <span className="text-ps-blue tabular-nums shrink-0">{(Math.ceil(delayRemaining / 100) / 10).toFixed(1)}s</span>
                        : processed ? <CheckCircle2 className="w-4 h-4 text-emerald-400 shrink-0" /> : null}
                    </div>
                  </div>
                }
                const meta = metadata(token)
                return <div key={`${index}:${token}`} data-active={active} data-processed={processed} data-sequence-index={index} data-payload-index={index}
                  className={cn('relative pl-4 pr-3 py-2.5 rounded-ps-xl border border-l-4 min-h-[72px] md:min-h-[88px] flex items-center justify-between space-x-3',
                    active ? 'bg-ps-blue/10 border-ps-blue/60' : failed ? 'bg-red-500/10 border-red-500/40' : skipped ? 'bg-white/[0.02] border-white/10' : processed ? 'bg-emerald-500/15 border-emerald-500/40' : 'bg-white/[0.025] border-white/5')}>
                  <div className="flex items-center space-x-3.5 min-w-0 flex-1">
                    <div className="relative shrink-0">
                      {metadataLoading && !meta.icon
                        ? <div data-icon-pending className="w-11 h-11 md:w-16 md:h-16 rounded-2xl border border-white/10 bg-white/5" />
                        : <PayloadIcon icon={meta.icon} name={meta.filename.split('/').pop()} className="w-11 h-11 md:w-16 md:h-16 text-xl" />}
                      <span className={cn('absolute -top-1.5 -left-1.5 w-5 h-5 rounded-full border border-black/60 flex items-center justify-center text-[10px] font-bold text-white', processed && !failed && !skipped ? 'bg-emerald-500' : 'bg-ps-blue')}>{index + 1}</span>
                    </div>
                    <div className="min-w-0 flex-1">
                      <PayloadName path={meta.filename} displayName={meta.name} version={meta.version}
                        className="text-white text-xl md:text-3xl leading-snug" versionClassName="text-xs md:text-sm px-2 py-1" />
                      {meta.author && <div className="text-xs md:text-sm text-zinc-500 truncate mt-1">{meta.author}</div>}
                    </div>
                  </div>
                  <div className="shrink-0 flex flex-col items-end space-y-1">
                    {active ? <Loader2 className="w-5 h-5 animate-spin text-ps-blue" /> : failed || skipped ? <AlertTriangle className={cn('w-5 h-5', failed ? 'text-red-400' : 'text-zinc-400')} />
                      : processed ? <CheckCircle2 className="w-7 h-7 text-emerald-400" /> : <div className="w-4 h-4 rounded-full border border-white/10" />}
                    {processed && outcomeLabel && <span className={cn('text-[10px] md:text-xs font-medium', failed ? 'text-red-400' : 'text-zinc-400')}>{outcomeLabel}</span>}
                  </div>
                </div>
              })}
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}

export default AutoloadOverlay
