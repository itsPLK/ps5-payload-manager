import React, { useEffect, useState } from 'react'
import { useTranslation } from 'react-i18next'
import { Folder, Package } from 'lucide-react'
import { mutationFetch } from '../../utils/mutationRequest'
import Modal from '../ui/Modal'

export default function ConsoleFiles({ onClose, onImport }) {
  const { t } = useTranslation()
  const [path, setPath] = useState('/')
  const [filter, setFilter] = useState('')
  const [result, setResult] = useState(null)
  const [error, setError] = useState(false)

  useEffect(() => {
    let active = true
    mutationFetch(`/manage:console_files?path=${encodeURIComponent(path)}`)
      .then(response => {
        if (!response.ok) throw new Error('Could not list console files')
        return response.json()
      })
      .then(data => {
        if (active) setResult(data)
      })
      .catch(() => {
        if (active) setError(true)
      })
    return () => { active = false }
  }, [path])

  function navigate(next) {
    setResult(null)
    setError(false)
    setFilter('')
    setPath(next)
  }

  const entries = (result?.entries || [])
    .filter(entry => entry.name.toLowerCase().includes(filter.trim().toLowerCase()))
    .sort((a, b) => Number(b.directory) - Number(a.directory) || a.name.localeCompare(b.name))

  return (
    <Modal show title={t('storage_hub.console_files')} onClose={onClose}>
      <div className="space-y-3">
        <div className="flex items-center gap-3">
          <button type="button" className="rounded-lg bg-white/10 px-3 py-2" disabled={path === '/'}
            onClick={() => navigate(path.slice(0, path.lastIndexOf('/')) || '/')}>
            {t('storage_hub.console_up')}
          </button>
          <span className="break-all font-mono text-sm">{path}</span>
        </div>
        <input type="search" value={filter} onChange={event => setFilter(event.target.value)}
          aria-label={t('storage_hub.console_filter')} placeholder={t('storage_hub.console_filter')}
          className="w-full rounded-lg bg-white/10 px-3 py-2" />
        <div className="max-h-[45vh] overflow-y-auto space-y-1">
          {error && <p role="alert">{t('storage_hub.console_error')}</p>}
          {!error && !result && <p role="status">{t('storage_hub.console_loading')}</p>}
          {result && entries.length === 0 && <p>{t('storage_hub.console_empty')}</p>}
          {entries.map(({ name, directory }) => {
            const next = `${path === '/' ? '' : path}/${name}`
            const Icon = directory ? Folder : Package
            return (
              <button type="button" key={name}
                className="flex w-full items-center gap-2 rounded-lg bg-white/5 px-3 py-2 text-left hover:bg-white/10"
                onClick={() => directory ? navigate(next) : onImport(next, name)}>
                <Icon className="h-4 w-4 shrink-0" aria-hidden="true" />
                <span className="min-w-0 flex-1 break-all">{name}</span>
                {!directory && <span>{t('storage_hub.console_install')}</span>}
              </button>
            )
          })}
        </div>
        {result?.truncated && <p role="status">{t('storage_hub.console_truncated')}</p>}
      </div>
    </Modal>
  )
}
