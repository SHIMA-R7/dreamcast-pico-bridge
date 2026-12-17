"""Recheck all acquired streams and finalize offline, without serial access."""
import argparse
import json
from pathlib import Path
from finalize_integrated import canonicalize, file_hash


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root',type=Path)
    args=parser.parse_args();root=args.root
    manifest=json.loads((root/'manifest.json').read_text())
    assert manifest['complete'] and manifest['drive_stop_return']==0
    assert not (root/'verified').exists(), 'verified already exists; do not overwrite it'
    for entry in manifest['results']:
        actual=file_hash(root/entry['file'])
        assert actual['bytes']==entry['bytes'] and actual['sha256']==entry['sha256'] and actual['crc32']==entry['device_crc32']
    out,final=canonicalize(root,manifest)
    print(json.dumps({'complete':True,'gdi':str(out/'disc.gdi'),'audit':final['audit']}))


if __name__=='__main__':
    if not __debug__:raise RuntimeError('Do not run this verification tool with python -O')
    main()
