#!/usr/bin/env python3
"""Unit tests for direct Git Releases sources (GitHub, Gitea/Forgejo, GitLab) in src/sources.c."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1' if sys.platform == 'darwin' else 'detect_leaks=1:halt_on_error=1')
os.environ.setdefault('UBSAN_OPTIONS', 'halt_on_error=1:print_stacktrace=1')

SHA = 'a' * 64

with tempfile.TemporaryDirectory(prefix='pldmgr-git-source-') as temp:
    build = Path(temp)
    (build / 'curl').mkdir()
    (build / 'curl' / 'curl.h').write_text(
        'typedef void CURL; typedef void CURLU; typedef int CURLcode; typedef long long curl_off_t;\n'
        'struct curl_blob { void *data; size_t len; unsigned int flags; };\n'
        '#define CURLE_OK 0\n#define CURLE_FAILED_INIT 2\n#define CURLE_HTTP_RETURNED_ERROR 22\n#define CURL_BLOB_COPY 1\n'
        '#define CURLINFO_RESPONSE_CODE 1\n'
        '#define CURLOPT_URL 1\n#define CURLOPT_WRITEFUNCTION 2\n#define CURLOPT_WRITEDATA 3\n'
        '#define CURLOPT_USERAGENT 4\n#define CURLOPT_CAINFO_BLOB 5\n#define CURLOPT_SSL_VERIFYPEER 6\n'
        '#define CURLOPT_SSL_VERIFYHOST 7\n#define CURLOPT_FOLLOWLOCATION 8\n#define CURLOPT_MAXREDIRS 9\n'
        '#define CURLOPT_MAXFILESIZE_LARGE 10\n#define CURLOPT_CONNECTTIMEOUT 11\n#define CURLOPT_TIMEOUT 12\n'
        '#define CURLOPT_FAILONERROR 13\n#define CURLOPT_PROTOCOLS 14\n#define CURLOPT_REDIR_PROTOCOLS 15\n'
        '#define CURLOPT_NOSIGNAL 16\n#define CURLPROTO_HTTP 1\n#define CURLPROTO_HTTPS 2\n'
        '#define CURLUPART_URL 1\n#define CURLUPART_SCHEME 2\n#define CURLUPART_USER 3\n#define CURLUPART_FRAGMENT 4\n'
        '#define CURLUE_NO_USER 1\n'
        'static inline CURL *curl_easy_init(void) { return 0; }\n'
        'static inline CURLcode curl_easy_setopt(CURL *c, int o, ...) { (void)c; (void)o; return 2; }\n'
        'static inline CURLcode curl_easy_perform(CURL *c) { (void)c; return 2; }\n'
        'static inline CURLcode curl_easy_getinfo(CURL *c, int i, ...) { (void)c; (void)i; return 2; }\n'
        'static inline const char *curl_easy_strerror(CURLcode c) { (void)c; return "stub"; }\n'
        'static inline void curl_easy_cleanup(CURL *c) { (void)c; }\n'
        'static inline CURLU *curl_url(void) { return 0; }\n'
        'static inline int curl_url_set(CURLU *u, int p, const char *s, unsigned int f) { (void)u; (void)p; (void)s; (void)f; return 1; }\n'
        'static inline int curl_url_get(CURLU *u, int p, char **s, unsigned int f) { (void)u; (void)p; (void)s; (void)f; return 1; }\n'
        'static inline void curl_url_cleanup(CURLU *u) { (void)u; }\n'
        'static inline void curl_free(void *p) { (void)p; }\n'
    )
    (build / 'assets_cacert_pem.h').write_text(
        'static const unsigned char assets_cacert_pem[] = {0};\n'
        'static const unsigned int assets_cacert_pem_len = 0;\n'
    )
    binary = build / 'github_source_tests'
    flags = shlex.split(os.environ.get('HOST_CC', 'clang')) + [
        '-std=c11', '-D_DEFAULT_SOURCE', '-g', '-O1',
        '-Wall', '-Wextra', '-I' + str(build), '-Iinclude', '-pthread',
        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
        '-Wl,--gc-sections', '-ffunction-sections', '-fdata-sections',
    ]
    srcs = [
        'src/sources.c', 'src/repository.c', 'src/json_helpers.c',
        'src/utils.c', 'src/slot.c', 'src/sha256.c',
        'tests/github_source_driver.c',
    ]
    subprocess.run(flags + srcs + ['-o', str(binary)], cwd=ROOT, check=True)

    # 1. URL parsing across GitHub, GitLab, Gitea/Forgejo, and rejections
    url_cases = [
        ('https://github.com/aydencharles/onionHEN', 'OK\tgithub\tgithub.com\taydencharles\tonionHEN'),
        ('https://github.com/EchoStretch/kstuff-ng/', 'OK\tgithub\tgithub.com\tEchoStretch\tkstuff-ng'),
        ('https://github.com/Pharaoh2k/ps5debug-NG/releases', 'OK\tgithub\tgithub.com\tPharaoh2k\tps5debug-NG'),
        ('https://github.com/drakmor/nanoDNS/releases/latest', 'OK\tgithub\tgithub.com\tdrakmor\tnanoDNS'),
        ('https://gitlab.com/mygroup/my-payload/-/releases', 'OK\tgitlab\tgitlab.com\tmygroup\tmy-payload'),
        ('https://git.example.org/team/tool/-/releases', 'OK\tgitea\tgit.example.org\tteam\ttool'),
        ('https://codeberg.org/dev/ps5-tool', 'OK\tgitea\tcodeberg.org\tdev\tps5-tool'),
        ('https://git.etawen.dev/earthonion/garlic-savemgr', 'OK\tgitea\tgit.etawen.dev\tearthonion\tgarlic-savemgr'),
        ('http://github.com/owner/repo', 'NO'),
        ('https://raw.githubusercontent.com/owner/repo/main/repo.json', 'NO'),
        ('https://github.com/owner/repo/blob/main/repo.json', 'NO'),
        ('https://github.com/owner/repo/releases/download/v1/a.elf', 'NO'),
        ('https://example.com/owner/payloads.json', 'NO'),
    ]
    for url, expected in url_cases:
        res = subprocess.run([str(binary), 'url', url], text=True, capture_output=True, check=True)
        assert res.stdout.strip() == expected, (url, res.stdout.strip(), expected)

    # 2. GitHub single-asset release with SHA-256 digest
    single = {
        'tag_name': 'v1.04',
        'published_at': '2026-12-01T12:00:00Z',
        'draft': False,
        'assets': [
            {'name': 'kstuff.elf.sha256', 'browser_download_url': 'https://github.com/EchoStretch/kstuff-ng/releases/download/v1.04/kstuff.elf.sha256'},
            {'name': 'kstuff.elf', 'browser_download_url': 'https://github.com/EchoStretch/kstuff-ng/releases/download/v1.04/kstuff.elf', 'digest': f'sha256:{SHA}'},
        ],
    }
    res = subprocess.run([str(binary), 'convert', 'github', 'github.com', 'EchoStretch', 'kstuff-ng'],
                         input=json.dumps(single), text=True, capture_output=True, check=True)
    doc = json.loads(res.stdout)
    assert doc['name'] == 'EchoStretch/kstuff-ng'
    assert len(doc['payloads']) == 1
    p = doc['payloads'][0]
    assert p['id'] == 'kstuff-ng' and p['filename'] == 'kstuff.elf' and p['checksum'] == SHA
    assert p['category'] == 'GitHub'

    # 3. Gitea/Forgejo array fallback (skips draft, picks first with .elf/.bin, multi-asset)
    gitea_multi = [
        {'tag_name': 'v0.5', 'draft': True, 'assets': [{'name': 'tool.elf', 'browser_download_url': 'https://codeberg.org/dev/tool/releases/download/v0.5/tool.elf'}]},
        {'tag_name': '0.4', 'published_at': '2026-11-10T00:00:00Z', 'draft': False, 'assets': [
            {'name': 'tool-ps5.elf', 'browser_download_url': 'https://codeberg.org/dev/tool/releases/download/0.4/tool-ps5.elf'},
            {'name': 'tool-ps4.bin', 'browser_download_url': 'https://codeberg.org/dev/tool/releases/download/0.4/tool-ps4.bin'},
        ]},
    ]
    res = subprocess.run([str(binary), 'convert', 'gitea', 'codeberg.org', 'dev', 'tool'],
                         input=json.dumps(gitea_multi), text=True, capture_output=True, check=True)
    doc = json.loads(res.stdout)
    assert len(doc['payloads']) == 2
    assert {x['id'] for x in doc['payloads']} == {'tool-ps5', 'tool-ps4'}
    assert doc['payloads'][0]['category'] == 'Git'
    assert doc['payloads'][0]['source'] == 'https://codeberg.org/dev/tool'

    # 4. GitLab releases array (assets.links with direct_asset_url)
    gitlab_rel = [
        {
            'tag_name': 'v2.1.0',
            'released_at': '2026-12-03T08:30:00Z',
            'assets': {
                'links': [
                    {'name': 'Release Notes', 'url': 'https://gitlab.com/mygroup/my-payload/-/wikis/v2'},
                    {'name': 'PS5 Binary', 'direct_asset_url': 'https://gitlab.com/mygroup/my-payload/-/releases/v2.1.0/downloads/my_payload.elf'},
                ]
            },
        }
    ]
    res = subprocess.run([str(binary), 'convert', 'gitlab', 'gitlab.com', 'mygroup', 'my-payload'],
                         input=json.dumps(gitlab_rel), text=True, capture_output=True, check=True)
    doc = json.loads(res.stdout)
    assert len(doc['payloads']) == 1
    p = doc['payloads'][0]
    assert p['id'] == 'my-payload' and p['filename'] == 'my_payload.elf' and p['version'] == 'v2.1.0'
    assert p['last_update'] == '2026-12-03' and p['category'] == 'GitLab'

    # 5. Release with no binary assets must fail cleanly
    empty = {'tag_name': 'v1.0', 'draft': False, 'assets': [{'name': 'README.txt', 'browser_download_url': 'https://github.com/a/b/releases/download/v1.0/README.txt'}]}
    res = subprocess.run([str(binary), 'convert', 'github', 'github.com', 'a', 'b'],
                         input=json.dumps(empty), text=True, capture_output=True)
    assert res.returncode != 0

print('github_source_tests (GitHub + Gitea/Forgejo + GitLab): ALL PASSED')
