import React, { useState } from 'react'
import { Terminal, ChevronRight, Globe, Languages, Plug } from 'lucide-react'
import { useTranslation } from 'react-i18next'
import { cn } from '../../utils/helpers'
import { LANGUAGE_NAMES } from '../../utils/localeSupport'

const FOLLOW_BROWSER_LANGUAGE = '__auto__'

const isFollowingBrowserLanguage = () => {
  try {
    return !localStorage.getItem('i18nextLng')
  } catch {
    return true
  }
}

const SettingRow = ({ title, description, children, icon: Icon, vertical, onClick }) => {
  const Row = onClick ? 'button' : 'div'
  return (
    <Row {...(onClick ? { type: 'button', onClick } : {})} className={cn(
      'group h-full w-full rounded-2xl border border-white/10 bg-white/[0.03] px-3 py-2.5 text-left transition-colors sm:px-4 sm:py-3',
      vertical ? 'flex min-w-0 flex-col justify-between gap-2' : 'grid grid-cols-[minmax(0,1fr)_auto] items-center gap-3',
      onClick && 'hover:border-ps-blue/50 hover:bg-ps-blue/5 focus-visible:ring-2 focus-visible:ring-ps-blue'
    )}>
      <span className="flex min-w-0 items-center gap-3">
        {Icon && (
          <span className="flex h-8 w-8 shrink-0 items-center justify-center rounded-lg bg-white/5 text-zinc-400">
            <Icon aria-hidden="true" className="h-4 w-4" />
          </span>
        )}
        <span className="min-w-0">
          <span className="block break-words text-sm font-bold leading-snug text-white sm:text-base">{title}</span>
          <span className="mt-0.5 block break-words text-sm leading-snug text-zinc-400">{description}</span>
        </span>
      </span>
      {onClick
        ? <ChevronRight aria-hidden="true" className="h-5 w-5 shrink-0 text-zinc-500 group-hover:text-ps-blue" />
        : <div className="min-w-0">{children}</div>}
    </Row>
  )
}

const SettingToggle = ({ label, checked, onClick }) => (
  <button type="button" role="switch" aria-checked={checked} aria-label={label} onClick={onClick}
    className="flex h-11 w-12 items-center rounded-full focus-visible:ring-2 focus-visible:ring-ps-blue">
    <span aria-hidden="true" className={cn('flex h-6 w-full items-center rounded-full p-0.5 transition-colors',
      checked ? 'bg-ps-blue' : 'bg-white/15')}>
      <span className={cn('h-5 w-5 rounded-full bg-white transition-transform', checked && 'translate-x-6')} />
    </span>
  </button>
)

const SettingsView = ({ config, onSaveConfig, setShowLogs, onNavigate, onClearCache }) => {
  const { t, i18n } = useTranslation()
  const showDashboardIcons = config.SHOW_DASHBOARD_ICONS !== false
  const autoOpen = config.AUTO_BROWSER_OPEN !== false
  const killDiscPlayer = config.KILL_DISC_PLAYER_ON_STARTUP !== false
  const autoInstall = config.AUTO_INSTALL_APP !== false
  const autoloadReturn = config.AUTOLOAD_RETURN_TO_DASHBOARD === true
  const autoloadReturnHome = config.AUTOLOAD_RETURN_HOME === true
  const autoloadDelay = config.AUTOLOAD_DELAY ?? 5
  const multiSources = config.MULTI_SOURCES_ENABLED === true
  // On unless the user turned it off (older configs have no value yet).
  const payloadApi = config.PAYLOAD_API_ENABLED !== false
  const [followBrowserLanguage, setFollowBrowserLanguage] = useState(isFollowingBrowserLanguage)

  const [clearingCache, setClearingCache] = useState(false)
  const [cacheMessage, setCacheMessage] = useState('')
  const handleClearCache = async () => {
    if (clearingCache) return
    setClearingCache(true)
    setCacheMessage('')
    try {
      await onClearCache()
      setCacheMessage(t('settings.cache_cleared', 'Repository cache cleared.'))
    } catch {
      setCacheMessage(t('settings.cache_failed', 'Could not clear repository cache.'))
    } finally { setClearingCache(false) }
  }

  const getLanguageDisplayName = lang => LANGUAGE_NAMES[lang] || lang;

  const currentLang = i18n.resolvedLanguage || i18n.language || 'en';
  const selectedLanguage = followBrowserLanguage ? FOLLOW_BROWSER_LANGUAGE : currentLang;

  const handleLanguageChange = async (event) => {
    const language = event.target.value;
    const followBrowser = language === FOLLOW_BROWSER_LANGUAGE;
    setFollowBrowserLanguage(followBrowser);
    try {
      if (followBrowser) {
        localStorage.removeItem('i18nextLng');
      } else {
        localStorage.setItem('i18nextLng', language);
      }
    } catch {
      // Continue with an in-memory language change if storage is unavailable.
    }
    await i18n.changeLanguage(followBrowser ? undefined : language);
  };

  const renderToggle = (key, title, description, checked, icon) => (
    <SettingRow key={key} title={title} description={description} icon={icon}>
      <SettingToggle label={title} checked={checked} onClick={() => onSaveConfig({ [key]: !checked })} />
    </SettingRow>
  )

  return (
    <div className="mx-auto w-full max-w-5xl space-y-5 md:space-y-7">
      <h2 className="text-2xl font-extrabold tracking-tight text-white md:text-3xl">
        {t("settings.title", "Settings")}
      </h2>

      {/* Startup Settings */}
      <section className="grid grid-cols-1 gap-3 xl:grid-cols-2">
        <SettingRow
          title={t("settings.language_title", "Language")}
          description={t("settings.language_desc", "Change the display language of the application.")}
          icon={Languages}
          vertical
        >
          <div className="space-y-1.5">
            <div className="relative">
              <select
                aria-label={t("settings.language_title", "Language")}
                value={selectedLanguage}
                onChange={handleLanguageChange}
                className="min-h-11 w-full cursor-pointer appearance-none rounded-xl border border-white/10 bg-[#121214] py-2 pl-3 pr-9 text-sm font-semibold text-white focus-visible:ring-2 focus-visible:ring-ps-blue"
              >
                <option value={FOLLOW_BROWSER_LANGUAGE} className="bg-[#121214]">
                  {t("settings.language_system_default", "System Default")}
                </option>
                {Object.keys(i18n.store.data).map(lang => (
                  <option key={lang} value={lang} className="bg-[#121214]">{getLanguageDisplayName(lang)}</option>
                ))}
              </select>
              <ChevronRight aria-hidden="true" className="pointer-events-none absolute right-3 top-1/2 h-4 w-4 -translate-y-1/2 rotate-90 text-zinc-400" />
            </div>
            <p className="text-xs leading-snug text-zinc-400">
              {t("settings.language_disclaimer", "Translations are community-driven and may contain errors.")}
            </p>
          </div>
        </SettingRow>

        {renderToggle('SHOW_DASHBOARD_ICONS', t("settings.dashboard_icons_title", "Dashboard Payload Icons"),
          t("settings.dashboard_icons_desc", "Show payload icons on the dashboard. Hiding them leaves more space for text."), showDashboardIcons)}
        {renderToggle('AUTO_BROWSER_OPEN', t("settings.auto_open_title", "Auto-open Browser"),
          t("settings.auto_open_desc", "Automatically launch the browser when Payload Manager payload is executed."), autoOpen)}
        {renderToggle('AUTO_INSTALL_APP', t("settings.auto_install_title", "Auto-install App Launcher"),
          t("settings.auto_install_desc", "Automatically install the Payload Manager app to the PS5 home screen."), autoInstall)}
        {renderToggle('KILL_DISC_PLAYER_ON_STARTUP', t("settings.kill_disc_title", "Kill Disc Player"),
          t("settings.kill_disc_desc", "Automatically terminate the Disc Player application on startup (for BD-JB users)."), killDiscPlayer)}
        {renderToggle('SCAN_USB_PAYLOADS', t("settings.scan_usb_title", "Scan USB Payloads"),
          t("settings.scan_usb_desc", "Enable scanning for .elf and .bin files in the root directory of USB drives (/mnt/usb0-7)."), Boolean(config.SCAN_USB_PAYLOADS))}
        {renderToggle('AUTOLOAD_RETURN_TO_DASHBOARD', t("settings.autoload_return_title", "Return After Autoload"),
          t("settings.autoload_return_desc", "Automatically return to the dashboard 3 seconds after all payloads load successfully."), autoloadReturn)}
        {renderToggle('AUTOLOAD_RETURN_HOME', t("settings.autoload_home_title", "Go Home After Autoload"),
          t("settings.autoload_home_desc", "Go to the PS5 home screen 3 seconds after all payloads load successfully, closing the browser. Only applies when Payload Manager opened the browser itself."), autoloadReturnHome)}

        <SettingRow
          title={t("settings.autoload_delay_title", "Autoload Delay")}
          description={t("settings.autoload_delay_desc", "Wait time before the autoload sequence begins.")}
          vertical
        >
          <div className="flex items-center gap-2">
            {[3, 5, 10].map(s => (
              <button
                key={s}
                type="button"
                aria-pressed={autoloadDelay === s}
                onClick={() => onSaveConfig({ AUTOLOAD_DELAY: s })}
                className={cn(
                  "min-h-11 flex-1 rounded-xl border px-2 text-sm font-bold transition-colors focus-visible:ring-2 focus-visible:ring-ps-blue",
                  autoloadDelay === s
                    ? "border-ps-blue bg-ps-blue text-white"
                    : "border-white/10 bg-white/5 text-zinc-300 hover:bg-white/10 hover:text-white"
                )}
              >
                {s}s
              </button>
            ))}
            {![3, 5, 10].includes(autoloadDelay) && <span className="shrink-0 text-sm font-bold text-sky-300">{autoloadDelay}s</span>}
          </div>
        </SettingRow>
      </section>

      {/* Multi-Source */}
      <section className="space-y-3">
        <h3 className="flex items-center gap-2 text-sm font-bold uppercase tracking-wider text-sky-300">
          <Globe aria-hidden="true" className="h-4 w-4" />
          <span>{t("settings.sources_title", "Payload Sources")}</span>
        </h3>

        <div className="grid grid-cols-1 gap-3 xl:grid-cols-2">
          {renderToggle('MULTI_SOURCES_ENABLED', t("settings.multi_sources_title", "Multiple Payload Sources"),
            t("settings.multi_sources_desc", "Enable third-party payload repositories. Payloads from multiple sources are grouped by catalog in the Manage tab."), multiSources, Globe)}
          {renderToggle('PAYLOAD_API_ENABLED', t("settings.payload_api_title", "Payload API"),
            t("settings.payload_api_desc", "Lets other payloads check for and install their own updates, and start installed payloads. Anyone on your local network can use it."), payloadApi, Plug)}

          <SettingRow
            title={t('settings.cache_title', 'Repository Cache')}
            description={t('settings.cache_desc', 'Clear downloaded catalogs and icons, then fetch fresh copies. Installed payloads and your settings are preserved.')}
            icon={Globe}
            vertical
          >
            <button type="button" onClick={handleClearCache} disabled={clearingCache}
              className="min-h-11 rounded-xl bg-white/10 px-4 py-2 text-sm font-bold hover:bg-ps-blue/20 focus-visible:ring-2 focus-visible:ring-ps-blue disabled:opacity-50">
              {clearingCache ? t('settings.cache_clearing', 'Clearing…') : t('settings.cache_clear', 'Clear Cache')}
            </button>
            {cacheMessage && <p role="status" className="mt-2 text-sm text-zinc-400">{cacheMessage}</p>}
          </SettingRow>

          {multiSources && (
            <SettingRow
              title={t("settings.manage_sources_title", "Manage Sources")}
              description={t("settings.manage_sources_desc", "Add, remove, or reorder your payload repositories.")}
              icon={Globe}
              onClick={() => onNavigate('sources')}
            />
          )}
        </div>
      </section>

      {/* Diagnostics */}
      <section className="space-y-3">
        <h3 className="flex items-center gap-2 text-sm font-bold uppercase tracking-wider text-sky-300">
          <Terminal aria-hidden="true" className="h-4 w-4" />
          <span>{t("settings.diagnostics_title", "Diagnostics")}</span>
        </h3>

        <SettingRow
          title={t("settings.log_viewer_title", "Open Log Viewer")}
          description={t("settings.log_viewer_desc", "Access real-time debug output from the Payload Manager daemon.")}
          icon={Terminal}
          onClick={() => setShowLogs(true)}
        />
      </section>
    </div>
  )
}

export default SettingsView
