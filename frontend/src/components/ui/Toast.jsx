import React, { useEffect, useId, useRef, useState } from 'react'
import { AlertTriangle, CheckCircle2, X } from 'lucide-react'
import { useTranslation } from 'react-i18next'
import { cn } from '../../utils/helpers'

const FADE_MS = 200

const Toast = ({ message, type = 'success', onClose }) => {
  const { t } = useTranslation()
  const messageId = useId()
  const [phase, setPhase] = useState('entering')
  const closeRef = useRef(onClose)

  useEffect(() => {
    closeRef.current = onClose
  }, [onClose])

  const dismiss = () => setPhase('closing')

  useEffect(() => {
    // Let the browser paint the initial opacity before transitioning in.
    let fadeFrame
    const firstFrame = requestAnimationFrame(() => {
      fadeFrame = requestAnimationFrame(() => {
        setPhase(current => current === 'entering' ? 'visible' : current)
      })
    })
    return () => {
      cancelAnimationFrame(firstFrame)
      if (fadeFrame !== undefined) cancelAnimationFrame(fadeFrame)
    }
  }, [])

  useEffect(() => {
    const timer = phase === 'closing'
      ? setTimeout(() => closeRef.current(), FADE_MS)
      : phase === 'visible' ? setTimeout(dismiss, 3000) : undefined
    return () => clearTimeout(timer)
  }, [phase])

  return (
    <div role={type === 'success' ? 'status' : 'alert'} className={cn(
      'shrink-0 rounded-2xl border shadow-2xl transition-opacity ease-in-out motion-reduce:transition-none',
      phase === 'visible' ? 'opacity-100' : 'opacity-0',
      type === 'success' ? "bg-emerald-950/90 border-emerald-500/50 text-emerald-400" : "bg-red-950/90 border-red-500/50 text-red-400"
    )} style={{ transitionDuration: `${FADE_MS}ms` }}>
      <button type="button" onClick={dismiss} disabled={phase === 'closing'}
        aria-label={t("app.buttons.close", "Close")} aria-describedby={messageId}
        className="group flex w-full cursor-pointer items-center gap-4 rounded-2xl p-5 text-left hover:bg-white/5 focus:outline-none focus:ring-2 focus:ring-inset focus:ring-current disabled:pointer-events-none pointer-events-auto">
        {type === 'success' ? <CheckCircle2 aria-hidden="true" className="w-6 h-6 shrink-0" /> : <AlertTriangle aria-hidden="true" className="w-6 h-6 shrink-0" />}
        <span id={messageId} className="min-w-0 flex-1 break-words font-bold uppercase tracking-tight">{message}</span>
        <span aria-hidden="true" className="flex h-6 w-6 shrink-0 items-center justify-center rounded-lg opacity-75 group-hover:bg-white/10 group-hover:opacity-100">
          <X className="w-5 h-5" />
        </span>
      </button>
    </div>
  )
}

export default Toast
