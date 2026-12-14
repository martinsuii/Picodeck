'use strict';

// ---------------------------------------------------------------------------
// Companion update check.
//
// Release tags follow the launcher version (e.g. v1.0.5), so the companion
// version comes from the release asset name:
//   PicoDeckCompanion-android-1.1.1.apk
// ---------------------------------------------------------------------------

const RELEASES_URL =
  'https://api.github.com/repos/martinsuii/Picodeck/releases/latest';
const DEFAULT_CACHE_MS = 5 * 60 * 1000;
const DEFAULT_TIMEOUT_MS = 8000;

const ASSET_RE = /^PicoDeckCompanion-android-(\d+\.\d+(?:\.\d+)?)\.apk$/i;

let cache = null;

function parseVersion(v) {
  const m = String(v == null ? '' : v).trim().match(/^v?(\d+)(?:\.(\d+))?(?:\.(\d+))?/i);
  if (!m) return null;
  return [Number(m[1]) || 0, Number(m[2]) || 0, Number(m[3]) || 0];
}

function compareVersions(a, b) {
  const pa = parseVersion(a);
  const pb = parseVersion(b);
  if (!pa || !pb) throw new Error('Invalid version');
  for (let i = 0; i < 3; i++) {
    if (pa[i] !== pb[i]) return pa[i] > pb[i] ? 1 : -1;
  }
  return 0;
}

function parseAssetVersion(name) {
  const m = String(name || '').match(ASSET_RE);
  return m ? m[1] : null;
}

function extractUpdateInfo(release) {
  if (!release || typeof release !== 'object') {
    throw new Error('Invalid release response');
  }
  let best = null;
  for (const asset of Array.isArray(release.assets) ? release.assets : []) {
    if (!asset || typeof asset.name !== 'string') continue;
    const version = parseAssetVersion(asset.name);
    if (!version) continue;
    if (!best || compareVersions(version, best.version) > 0) {
      best = {
        version,
        assetName: asset.name,
        downloadUrl: asset.browser_download_url || asset.url || null,
      };
    }
  }
  if (!best) {
    throw new Error('Latest release has no companion APK asset');
  }
  return {
    latestVersion: best.version,
    assetName: best.assetName,
    downloadUrl: best.downloadUrl,
    releaseUrl: release.html_url || null,
    releaseTag: release.tag_name || null,
    publishedAt: release.published_at || null,
  };
}

/**
 * Fetch the latest GitHub release and compare its companion version.
 * Successful results are cached for cacheMs.
 */
async function checkForUpdate(opts = {}) {
  const currentVersion = opts.currentVersion;
  if (!parseVersion(currentVersion)) throw new Error('Invalid current version');
  const cacheMs = opts.cacheMs == null ? DEFAULT_CACHE_MS : opts.cacheMs;
  const now = typeof opts.now === 'function' ? opts.now() : Date.now();
  const useCache = opts.cache !== false;
  if (useCache && cache && cache.currentVersion === currentVersion && now - cache.at < cacheMs) {
    return { ...cache.result, cached: true };
  }

  const fetchImpl = opts.fetchImpl || global.fetch;
  if (typeof fetchImpl !== 'function') throw new Error('fetch is not available');
  const timeoutMs = opts.timeoutMs == null ? DEFAULT_TIMEOUT_MS : opts.timeoutMs;
  const controller = typeof AbortController === 'function' ? new AbortController() : null;
  const timer = controller
    ? setTimeout(() => controller.abort(), Math.max(1, timeoutMs))
    : null;

  let res;
  try {
    res = await fetchImpl(opts.url || RELEASES_URL, {
      headers: {
        Accept: 'application/vnd.github+json',
        'User-Agent': 'PicoDeckCompanion/' + currentVersion,
      },
      signal: controller ? controller.signal : undefined,
    });
  } catch (e) {
    if (e && (e.name === 'AbortError' || /abort/i.test(String(e.message || '')))) {
      throw new Error('Update check timed out');
    }
    throw new Error('Could not reach GitHub: ' + (e && e.message ? e.message : String(e)));
  } finally {
    if (timer) clearTimeout(timer);
  }

  if (!res.ok) {
    if (res.status === 403 || res.status === 429) {
      throw new Error('GitHub rate limit reached (HTTP ' + res.status + ')');
    }
    throw new Error('GitHub returned HTTP ' + res.status);
  }

  let release;
  try {
    release = await res.json();
  } catch {
    throw new Error('Invalid JSON from GitHub');
  }
  const info = extractUpdateInfo(release);
  const updateAvailable = compareVersions(info.latestVersion, currentVersion) > 0;
  const result = {
    currentVersion,
    latestVersion: info.latestVersion,
    updateAvailable,
    assetName: info.assetName,
    downloadUrl: info.downloadUrl,
    releaseUrl: info.releaseUrl,
    releaseTag: info.releaseTag,
    publishedAt: info.publishedAt,
    checkedAt: new Date(now).toISOString(),
  };
  if (useCache) cache = { currentVersion, at: now, result };
  return { ...result, cached: false };
}

function clearCache() {
  cache = null;
}

module.exports = {
  RELEASES_URL,
  ASSET_RE,
  parseVersion,
  compareVersions,
  parseAssetVersion,
  extractUpdateInfo,
  checkForUpdate,
  clearCache,
};
