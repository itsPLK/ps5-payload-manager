import React, { useCallback, useEffect, useRef, useState } from 'react'
import { ArrowLeft, ArrowRight, Loader2 } from 'lucide-react'
import { useTranslation } from 'react-i18next'
import { cn, parsePayloadName } from '../../utils/helpers'
import { AUTOLOAD_SIDES } from '../../utils/autoloadSides'

// Shown instead of the countdown while the backend waits for a side. Left and
// right move focus between the two buttons, so X (or Enter) presses the focused
// one; pointing and clicking works too.
const AutoloadChoiceOverlay = ({ config = {}, items = [], onChoose, onCancel }) => {
  const { t } = useTranslation()
  const [selected, setSelected] = useState('left')
  const [pending, setPending] = useState(null)
  const [failed, setFailed] = useState(false)
  const leftRef = useRef(null), rightRef = useRef(null), pendingRef = useRef(false)

  const choose = useCallback(async side => {
    if (pendingRef.current) return
    pendingRef.current = true
    setPending(side)
    setFailed(false)
    // On success stay pending until the status poll replaces this screen.
    if (await onChoose(side)) return
    pendingRef.current = false
    setPending(null)
    setFailed(true)
  }, [onChoose])

  useEffect(() => { leftRef.current?.focus() }, [])
  useEffect(() => {
    const onKeyDown = event => {
      const left = event.key === 'ArrowLeft' || event.keyCode === 37
      const right = event.key === 'ArrowRight' || event.keyCode === 39
      if (left || right) {
        event.preventDefault()
        ;(left ? leftRef : rightRef).current?.focus()
      } else if ((event.key === 'Enter' || event.keyCode === 13) && !event.repeat && document.activeElement?.tagName !== 'BUTTON') {
        event.preventDefault()
        void choose(selected)
      }
    }
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [choose, selected])

  const names = list => (typeof list === 'string' ? list.split(',') : []).filter(key => key && !key.startsWith('!')).map(key => {
    const item = items.find(entry => entry.slot === key || entry.path === key || entry.filename === key)
    return item?.name || parsePayloadName(item?.filename || key.replace(/^repo\/(.+)@[a-f0-9]{8}$/i, '$1')).displayName
  })

  const renderSide = (side, ref, label, Icon, list) => {
    const payloads = names(list)
    return (
      <button
        ref={ref}
        type="button"
        data-choice={side}
        aria-disabled={pending !== null}
        onFocus={() => setSelected(side)}
        onMouseEnter={event => event.currentTarget.focus()}
        onClick={() => choose(side)}
        className={cn(
          'flex flex-col items-center justify-center min-w-0 min-h-[260px] md:min-h-[420px] p-5 md:p-10 rounded-3xl border-2 text-center transition-colors outline-none',
          selected === side ? 'bg-ps-blue/20 border-ps-blue text-white' : 'bg-white/[0.03] border-white/10 text-zinc-400'
        )}
      >
        {pending === side
          ? <Loader2 className="w-14 h-14 md:w-24 md:h-24 animate-spin text-ps-blue" />
          : <Icon className={cn('w-14 h-14 md:w-24 md:h-24', selected === side ? 'text-ps-blue' : 'text-zinc-600')} />}
        <span className="mt-5 text-sm md:text-xl font-bold uppercase">{label}</span>
        <span className="mt-1 text-3xl md:text-6xl font-extrabold">{AUTOLOAD_SIDES[side]}</span>
        <span className="mt-5 w-full text-sm md:text-lg text-zinc-400 break-words">
          {payloads.length ? payloads.join(', ') : t('autoload.sequence_empty', 'Sequence Empty')}
        </span>
      </button>
    )
  }

  return (
    <div className="fixed inset-0 bg-[#08080a] z-[9999] px-5 md:px-10 py-6 overflow-y-auto custom-scrollbar">
      <div className="mx-auto w-full max-w-[1400px] min-h-full flex flex-col justify-center space-y-6 md:space-y-10">
        <div className="text-center space-y-2">
          <h2 className="text-2xl md:text-5xl font-bold text-white">{t('autoload_overlay.choose_title', 'Choose What to Load')}</h2>
          <p className="text-sm md:text-xl text-zinc-400">{t('autoload_overlay.choose_hint', 'Press left or right, then X.')}</p>
          {failed && <p role="alert" className="text-red-400">{t('autoload_overlay.choose_failed', 'Could not start the sequence. Try again.')}</p>}
        </div>
        {/* Left must stay on the left in right-to-left locales. */}
        <div dir="ltr" className="grid grid-cols-2 gap-4 md:gap-8">
          {renderSide('left', leftRef, t('autoload.side_left', 'Left'), ArrowLeft, config.AUTOLOAD_LIST)}
          {renderSide('right', rightRef, t('autoload.side_right', 'Right'), ArrowRight, config.AUTOLOAD_LIST_RIGHT)}
        </div>
        <button type="button" onClick={onCancel}
          className="self-center px-10 py-4 rounded-2xl text-lg font-bold border bg-white/5 border-white/10 text-white hover:bg-red-600 hover:border-red-600 transition-colors">
          {t('autoload_overlay.abort_btn', 'Abort Autoload')}
        </button>
      </div>
    </div>
  )
}

export default AutoloadChoiceOverlay
