import React, { useId, useState } from 'react'
import { useTranslation } from 'react-i18next'
import Modal from './Modal'
import PayloadIcon from './PayloadIcon'
import { makePayloadIcon } from '../../utils/payloadAppearance'

export default function PayloadAppearanceEditor({ payload, appearance, categories, onClose, onSave }) {
  const { t } = useTranslation()
  const formId = useId()
  const [name, setName] = useState(appearance?.name || payload.name)
  const [category, setCategory] = useState(() => {
    const saved = appearance?.category || ''
    return categories.find(label => label.toLowerCase() === saved.toLowerCase()) || saved
  })
  const [creatingCategory, setCreatingCategory] = useState(false)
  // undefined keeps the installed icon, null removes it, and a data URL replaces it.
  const [icon, setIcon] = useState(undefined)
  const [reading, setReading] = useState(false)
  const [saving, setSaving] = useState(false)
  const [error, setError] = useState(null)
  const preview = (icon === undefined ? appearance?.icon : icon) || payload.icon
  const categoryRequired = creatingCategory && !category.trim()
  const fieldClass = 'w-full rounded-xl border border-white/10 bg-black/30 px-4 py-3 text-white focus:border-ps-blue focus:outline-none'

  const handleImage = async event => {
    const file = event.target.files?.[0]
    event.target.value = ''
    if (!file) return

    setReading(true)
    setError(null)
    try {
      setIcon(await makePayloadIcon(file))
    } catch {
      setError(t("payload_appearance.invalid_icon", "Choose a valid PNG or JPEG image up to 5 MB."))
    } finally {
      setReading(false)
    }
  }

  const submit = async event => {
    event.preventDefault()
    if (reading || saving || categoryRequired) return
    setSaving(true)
    setError(null)
    const trimmed = name.trim()
    const label = category.trim()
    const existing = categories.find(value => value.toLowerCase() === label.toLowerCase())
    const result = await onSave(payload.slot, { name: trimmed === payload.name ? '' : trimmed, icon, category: existing || label })
    if (result !== true) {
      setError(result || t("app.toasts.save_failed", "Save failed"))
      setSaving(false)
    }
  }

  return (
    <Modal show title={t("payload_appearance.edit", "Edit Payload")} onClose={saving ? undefined : onClose} footer={
      <>
        <button type="button" onClick={onClose} disabled={saving} className="flex-1 rounded-xl bg-white/5 px-4 py-3 font-bold hover:bg-white/10 disabled:opacity-50">
          {payload.uploaded ? t("app.buttons.close", "Close") : t("app.buttons.cancel", "Cancel")}
        </button>
        <button type="submit" form={formId} disabled={reading || saving || categoryRequired} className="flex-1 rounded-xl bg-ps-blue px-4 py-3 font-bold text-white hover:bg-ps-blue/80 disabled:opacity-50">
          {t("payload_appearance.save", "Save")}
        </button>
      </>
    }>
      <form id={formId} onSubmit={submit} className="space-y-4 text-sm">
        <label className="block space-y-2">
          <span>{t("storage_hub.sort_name", "Name")}</span>
          <input type="text" autoFocus maxLength={120} value={name} placeholder={payload.name} disabled={saving}
            onChange={event => setName(event.target.value)}
            className={fieldClass} />
        </label>
        <label className="block space-y-2">
          <span>{t("storage_hub.sort_category", "Category")}</span>
          <select value={creatingCategory ? 'new' : `category:${category}`} disabled={saving}
            onChange={event => {
              const value = event.target.value
              setCreatingCategory(value === 'new')
              setCategory(value === 'new' ? '' : value.slice('category:'.length))
            }} className={fieldClass}>
            <option value="category:">{t("payload_appearance.uncategorized", "Uncategorized")}</option>
            {categories.map(label => <option key={label} value={`category:${label}`}>{label}</option>)}
            <option value="new">{t("payload_appearance.new_category", "New category…")}</option>
          </select>
        </label>
        {creatingCategory && (
          <label className="block space-y-2">
            <span>{t("payload_appearance.category_name", "Category name")}</span>
            <input type="text" maxLength={48} value={category} required disabled={saving}
              onChange={event => setCategory(event.target.value)} className={fieldClass} />
          </label>
        )}
        <div className="flex items-center gap-4">
          <PayloadIcon icon={preview} name={payload.filename} className="w-14 h-14" />
          <label className="min-w-0 flex-1 space-y-2">
            <span className="block">{t("payload_appearance.icon", "Icon")}</span>
            <input type="file" accept="image/png,image/jpeg" onChange={handleImage} disabled={reading || saving}
              className="block w-full text-sm text-zinc-400 file:mr-3 file:rounded-lg file:border-0 file:bg-white/10 file:px-3 file:py-2 file:text-white" />
          </label>
        </div>
        <button type="button" disabled={reading || saving} onClick={() => {
          setName(payload.name)
          setCategory('')
          setCreatingCategory(false)
          setIcon(null)
          setError(null)
        }} className="text-zinc-300 underline hover:text-white disabled:opacity-50">
          {t("payload_appearance.reset", "Restore Defaults")}
        </button>
        {error && <p role="alert" className="text-red-400">{error}</p>}
      </form>
    </Modal>
  )
}
