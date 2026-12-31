import { useEffect, useState } from 'react';
import { ChevronDown, History, Loader2 } from 'lucide-react';
import { useTranslation } from 'react-i18next';
import { apiFetch } from '../../utils/mutationRequest';
import { createRequestScope } from '../../utils/requestScope';
import { compareVersions } from '../../utils/versions';

function releaseAction(release, installedRelease, translate) {
  if (!installedRelease?.version) {
    return translate('payload_detail.install', 'Install');
  }

  const comparison = compareVersions(release.version, installedRelease.version);

  if (comparison < 0) {
    return translate('payload_detail.downgrade', 'Downgrade');
  }

  if (comparison > 0) {
    return translate('payload_detail.update', 'Update');
  }

  const differentBuild =
    release.checksum &&
    installedRelease.checksum &&
    release.checksum.toLowerCase() !== installedRelease.checksum.toLowerCase();

  if (release.version !== installedRelease.version || differentBuild) {
    return translate('payload_detail.reinstall', 'Reinstall');
  }

  return null;
}

export default function PayloadVersions({
  payload,
  srcUrl,
  statusInfo,
  isInstalling,
  onSelect,
}) {
  const { t: translate } = useTranslation();

  const [isOpen, setIsOpen] = useState(false);
  const [versions, setVersions] = useState(null);
  const [loadFailed, setLoadFailed] = useState(false);

  const installedRelease = statusInfo?.installedSlot;

  const versionQuery = new URLSearchParams({
    id: payload.id,
    source_url: srcUrl || '',
  }).toString();

  useEffect(() => {
    if (!isOpen || versions || loadFailed) {
      return;
    }

    const scope = createRequestScope();

    async function loadVersions() {
      try {
        const response = await apiFetch(`/repository_versions?${versionQuery}`, {
          signal: scope.signal,
        });

        if (!response.ok) {
          throw Error();
        }

        const data = await response.json();

        if (!data.ok || !Array.isArray(data.versions)) {
          throw Error();
        }

        if (!scope.aborted) {
          setVersions(data.versions);
        }
      } catch {
        if (!scope.aborted) {
          setLoadFailed(true);
        }
      }
    }

    loadVersions();

    return () => scope.abort();
  }, [isOpen, versions, loadFailed, versionQuery]);

  // When the catalog itself is older, its usual one-click action is hidden.
  const releases = versions ? [...versions] : [];

  if (statusInfo?.status === 'older' && payload.version) {
    releases.push(payload);
  }

  releases.sort((left, right) =>
    compareVersions(
      right.version,
      left.version,
      right.last_update,
      left.last_update
    )
  );

  return (
    <div className="mt-6 glass-panel rounded-2xl border border-white/10 bg-black/20">
      <button
        type="button"
        aria-expanded={isOpen}
        onClick={() => setIsOpen(!isOpen)}
        className="flex items-center w-full gap-2 p-5 sm:p-6 text-lg sm:text-xl font-bold text-white hover:text-ps-blue transition-colors focus-visible:outline-ps-blue"
      >
        <History className="w-5 h-5 text-ps-blue shrink-0" />
        <span className="flex-1 text-start">
          {translate('payload_detail.other_versions', 'Other Versions')}
        </span>
        <ChevronDown className={`w-5 h-5 shrink-0 transition-transform ${isOpen ? 'rotate-180' : ''}`} />
      </button>

      {isOpen && (
        <div className="px-5 pb-5 sm:px-6 sm:pb-6 text-sm text-zinc-400">
          {installedRelease?.version && (
            <p className="mb-3 text-emerald-400">
              {translate('payload_detail.installed', 'Installed')}{' '}
              <bdi>{installedRelease.version}</bdi>
            </p>
          )}

          {loadFailed ? (
            <div role="alert" className="flex flex-wrap items-center gap-3">
              {translate('payload_detail.versions_error', 'Could not load versions.')}
              <button
                type="button"
                className="text-ps-blue hover:text-white font-bold"
                onClick={() => setLoadFailed(false)}
              >
                {translate('active_processes.retry', 'Retry')}
              </button>
            </div>
          ) : !versions ? (
            <p role="status" className="flex items-center gap-2">
              <Loader2 className="w-4 h-4 animate-spin" />
              {translate('payload_detail.loading_versions', 'Loading versions...')}
            </p>
          ) : !releases.length ? (
            <p role="status">
              {translate('payload_detail.no_versions', 'No other versions available.')}
            </p>
          ) : (
            <ul className="divide-y divide-white/10 max-h-80 overflow-y-auto">
              {releases.map(release => {
                const action = releaseAction(release, installedRelease, translate);
                const label = action || translate('payload_detail.installed', 'Installed');

                return (
                  <li key={release.version} className="flex flex-wrap items-center gap-3 py-3">
                    <div className="flex-1 min-w-0 break-words">
                      <bdi className="font-bold text-base text-white">{release.version}</bdi>
                      {release.last_update && (
                        <p className="text-xs mt-1">{release.last_update}</p>
                      )}
                    </div>
                    <button
                      type="button"
                      disabled={!action || isInstalling}
                      aria-label={`${label} ${release.version}`}
                      className="px-4 py-2 rounded-xl font-bold bg-ps-blue hover:bg-ps-blue/80 enabled:text-white disabled:bg-white/5 disabled:text-zinc-400 disabled:pointer-events-none"
                      onClick={() => onSelect(release)}
                    >
                      {label}
                    </button>
                  </li>
                );
              })}
            </ul>
          )}
        </div>
      )}
    </div>
  );
}
