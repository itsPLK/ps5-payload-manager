import React from 'react'
import { QRCodeSVG } from 'qrcode.react'
import { useTranslation } from 'react-i18next'

export default function RemoteAccessCard({ url, description }) {
  const { t } = useTranslation()

  const title = t("storage_hub.remote_management_title", "Remote Management")
  return (
    <section aria-label={title} className="glass-card flex flex-col items-center gap-5 rounded-ps-2xl border border-white/10 p-4 sm:flex-row sm:p-5">
      {url && (
        <div className="shrink-0 overflow-hidden rounded-xl bg-white">
          <QRCodeSVG value={url} title={url} size={160} level="M" marginSize={4} />
        </div>
      )}
      <div className="min-w-0 space-y-2 text-center sm:text-left">
        <h3 className="text-lg font-bold text-white">{title}</h3>
        {url && (
          <a href={url} className="break-all font-mono font-semibold text-sky-300 underline underline-offset-4 hover:text-white">
            {url}
          </a>
        )}
        <p className="max-w-lg text-sm text-zinc-400">
          {url
            ? description || t("storage_hub.remote_management_desc", "Access this dashboard from your computer or phone to manage and upload payloads directly from your local network.")
            : t("storage_hub.remote_management_waiting", "Open Payload Manager on a network-connected PS5 to display its address and QR code.")}
        </p>
      </div>
    </section>
  )
}
