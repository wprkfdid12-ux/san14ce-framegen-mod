#!/usr/bin/env python3
# 프레임 생성 모드 — 깃허브 저장소에 새 판을 올릴 준비 (판 목록·파일 목록·파일 자리 만들기)
#
# 쓰는 법:
#   python3 make_release.py <설치기 옆 '파일' 폴더> <설치기 exe> <저장소 폴더> <판 설명 json>
#
# 판 설명 json 예:
#   {"tag": "v1.0", "date": "2026-11-29", "title": "첫 정식판", "game": "11월 5일 업데이트판",
#    "installer": 1, "notes": ["...", "..."], "remove": []}
#
# 하는 일:
#   1) '파일' 폴더의 manifest.json 을 읽고, 조각(.000 .001 …)으로 나뉜 큰 파일은 합쳐서 크기·SHA-256 확인
#   2) 저장소 updates/files/<sha 앞 16자>/<이름> 에 파일을 둠 (같은 내용이면 판이 바뀌어도 한 번만 올라감)
#   3) updates/<판>/manifest.json (받을 주소 포함) 쓰기
#   4) 설치기를 updates/installer/FrameGenSetup.exe 와 저장소 맨 위 '프레임생성모드_설치기.exe' 로 복사
#   5) updates/index.json 에 판을 넣거나(같은 판이면 바꿈) 새로 씀 — 설치기는 이 파일만 보고 새 판을 앎
import hashlib, json, os, shutil, sys


def read_whole(pkg, rel):
    p = os.path.join(pkg, rel)
    if os.path.isfile(p):
        return open(p, 'rb').read()
    parts, i = [], 0
    while os.path.isfile('%s.%03d' % (p, i)):
        parts.append(open('%s.%03d' % (p, i), 'rb').read())
        i += 1
    if not parts:
        sys.exit('파일 없음: ' + rel)
    return b''.join(parts)


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__ or '인자 4개가 필요합니다')
    pkg, exe, repo, descp = sys.argv[1:5]
    desc = json.load(open(descp, encoding='utf-8'))
    man = json.load(open(os.path.join(pkg, 'manifest.json'), encoding='utf-8'))
    tag = desc['tag']
    if man['tag'] != tag:
        sys.exit('판 번호가 다름: 파일 폴더 %s / 설명 %s' % (man['tag'], tag))

    out_files = []
    for f in man['files']:
        data = read_whole(pkg, f['path'])
        sha = hashlib.sha256(data).hexdigest()
        if len(data) != f['size'] or sha != f['sha256']:
            sys.exit('크기·SHA 다름: %s (%d / %d)' % (f['path'], len(data), f['size']))
        name = f['path'].replace('\\', '/').split('/')[-1]
        url = 'updates/files/%s/%s' % (sha[:16], name)
        dst = os.path.join(repo, url)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if not (os.path.isfile(dst) and os.path.getsize(dst) == len(data)):
            open(dst, 'wb').write(data)
        out_files.append({'path': f['path'], 'size': len(data), 'sha256': sha, 'url': url})
        print('  %-48s %10d  %s' % (f['path'], len(data), url))

    m = {'tag': tag, 'date': desc.get('date', man.get('date', '')), 'files': out_files}
    if desc.get('remove'):
        m['remove'] = desc['remove']
    mrel = 'updates/%s/manifest.json' % tag
    os.makedirs(os.path.join(repo, os.path.dirname(mrel)), exist_ok=True)
    json.dump(m, open(os.path.join(repo, mrel), 'w', encoding='utf-8'), ensure_ascii=False, indent=1)

    ex = open(exe, 'rb').read()
    os.makedirs(os.path.join(repo, 'updates/installer'), exist_ok=True)
    open(os.path.join(repo, 'updates/installer/FrameGenSetup.exe'), 'wb').write(ex)
    open(os.path.join(repo, '프레임생성모드_설치기.exe'), 'wb').write(ex)

    ip = os.path.join(repo, 'updates/index.json')
    idx = json.load(open(ip, encoding='utf-8')) if os.path.isfile(ip) else {}
    rels = [r for r in idx.get('releases', []) if r.get('tag') != tag]
    rels.append({'tag': tag, 'date': m['date'], 'title': desc.get('title', ''), 'game': desc.get('game', ''),
                 'manifest': mrel, 'notes': desc.get('notes', [])})

    def key(t):
        return [int(x) if x.isdigit() else 0 for x in t.lstrip('vV').split('.')]
    rels.sort(key=lambda r: key(r['tag']), reverse=True)
    idx = {'installer': int(desc.get('installer', idx.get('installer', 1))),
           'installer_url': 'updates/installer/FrameGenSetup.exe',
           'installer_sha256': hashlib.sha256(ex).hexdigest(), 'installer_size': len(ex), 'releases': rels}
    json.dump(idx, open(ip, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print('판 목록: %s (판 %d개, 최신 %s) · 설치기 v%d %d바이트' % (ip, len(rels), rels[0]['tag'], idx['installer'], len(ex)))


if __name__ == '__main__':
    main()
