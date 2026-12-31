// Exercise the actual detail panel, install request and status refresh against the local mock.
import assert from 'node:assert/strict'
import { execFile } from 'node:child_process'
import { mkdtemp, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { promisify } from 'node:util'
import { createServer } from '../frontend/node_modules/vite/dist/node/index.js'

process.chdir(fileURLToPath(new URL('../frontend/', import.meta.url)))

const { app } = await import('../frontend/mock-server.js')
const chrome = process.env.CHROME_BIN || (process.platform === 'darwin'
  ? '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
  : '/usr/bin/google-chrome')

async function exercisePicker() {
  const button = label => Array.from(document.querySelectorAll('button'))
    .find(node => (node.getAttribute('aria-label') || node.textContent.trim()) === label)

  async function until(condition, label) {
    for (let attempt = 0; attempt < 240; attempt++) {
      if (await condition()) {
        return
      }

      await new Promise(resolve => setTimeout(resolve, 50))
    }

    throw Error('Timed out waiting for ' + label + ': ' + document.body.innerText.slice(0, 300))
  }

  async function click(label) {
    await until(() => button(label) && !button(label).disabled, label)
    button(label).click()
  }

  async function expectVersion(version) {
    await until(async () => {
      const { items } = await (await fetch('/list_payloads')).json()
      const [installedClock] = items

      return items.length === 1 &&
        installedClock.version === version &&
        installedClock.filename === 'sample-clock-' + version.slice(1) + '.elf' &&
        installedClock.checksum === version[1].repeat(64) &&
        installedClock.source_url === 'https://example.com/community-payloads.json'
    }, 'installed metadata for ' + version)
  }

  await until(
    () => document.querySelector('#cloud-repository button') &&
      document.body.textContent.includes('Community Payloads'),
    'community repository'
  )

  const card = text => Array.from(document.querySelectorAll('#cloud-repository button'))
    .find(node => node.textContent.includes(text))

  if (!card('Sample Clock')) {
    card('Community Payloads').click()
  }

  await until(() => card('Sample Clock'), 'clock release')
  card('Sample Clock').click()

  await click('Other Versions')
  await click('Retry')
  await click('Install v1.0')
  await expectVersion('v1.0')
  await until(() => button('Installed v1.0')?.disabled, 'disabled installed version')

  await click('Update v2.0')
  await expectVersion('v2.0')

  await click('Update')
  await expectVersion('v3.0')

  await click('Downgrade v1.0')
  await expectVersion('v1.0')
  await until(() => button('Installed v1.0')?.disabled, 'installed version after downgrade')
}

const requestedVersions = []
let versionRequestCount = 0

const vite = await createServer({
  server: { host: '127.0.0.1', port: 0 },
  plugins: [{
    name: 'version-picker-test',
    configureServer(server) {
      server.middlewares.use((request, response, next) => {
        if (request.url === '/autoload_status') {
          return response.end(JSON.stringify({ remaining: -1, state: 'disabled' }))
        }

        if (request.url.startsWith('/repository_versions?') && ++versionRequestCount === 1) {
          response.statusCode = 503
          return response.end(JSON.stringify({ ok: false }))
        }

        if (request.url.startsWith('/repository_install?')) {
          assert.equal(request.method, 'POST')
          assert.equal(request.headers['x-pldmgr-request'], '1')
          requestedVersions.push(new URL(request.url, 'http://local').searchParams.get('version'))
        }

        if (/^\/(repository_|list_payloads|getip|version|get_config|history_list|set_config)/.test(request.url)) {
          return app(request, response)
        }

        next()
      })
    },

    transformIndexHtml() {
      return [{
        tag: 'script',
        children: `(${exercisePicker})().then(
          () => {
            document.body.dataset.result = "passed"
          },
          error => {
            document.body.dataset.result = error.message
          }
        )`,
      }]
    },
  }],
})

const profile = await mkdtemp(join(tmpdir(), 'pldmgr-versions-'))

try {
  await vite.listen()

  const { stdout } = await promisify(execFile)(chrome, [
    '--headless',
    '--disable-background-networking',
    '--disable-sync',
    '--no-first-run',
    '--user-data-dir=' + profile,
    '--lang=en-US',
    '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1',
    '--virtual-time-budget=60000',
    '--dump-dom',
    `http://127.0.0.1:${vite.httpServer.address().port}/#/storage`,
  ], { timeout: 60000, maxBuffer: 16 * 1024 * 1024 })

  const result = stdout.match(/<body[^>]*data-result="([^"]+)"/)?.[1]
  assert.equal(result, 'passed', result || 'Browser fixture did not finish')
  assert.deepEqual(requestedVersions, ['v1.0', 'v2.0', null, 'v1.0'])
  console.log('Version picker: retry, older install, intermediate update, latest update, downgrade passed')
} finally {
  await vite.close()
  await rm(profile, { recursive: true, force: true })
}
