from boundary_codec import *

def file_hash(path):
    sha, crc, size = hashlib.sha256(), 0, 0
    with path.open('rb') as f:
        while chunk := f.read(1048576):
            sha.update(chunk); crc=binascii.crc32(chunk,crc); size+=len(chunk)
    return {'bytes':size,'sha256':sha.hexdigest(),'crc32':f'{crc:08x}'}

def normalize_tail(sources, first):
    data=list(sources.values()); size=len(data[0]); assert size==150*2352
    assert all(len(d)==size for d in data)
    supplemental_identical = data[1]==data[2]
    accepted, evidence, support = {}, [], {}
    for name, raw in sources.items():
        pos=raw.find(sync)
        while pos>=0:
            s=raw[pos:pos+2352]
            if len(s)==2352:
                for encoding, sector in [('plain',s),('descrambled',s[:12]+bytes(x^y for x,y in zip(s[12:],scramble)))]:
                    if not valid(sector): continue
                    address=fad(sector)
                    if not first<=address<first+150: continue
                    if address in accepted: assert accepted[address]==sector, ('Conflicting EDC/ECC-valid sector',address)
                    accepted[address]=sector
                    support.setdefault(address,set()).add(name)
                    evidence.append({'source':name,'offset':pos,'encoding':encoding,'fad':address})
            pos=raw.find(sync,pos+1)
    prefix=min(accepted)-first if accepted else 150
    assert all(d[:prefix*2352]==data[0][:prefix*2352] for d in data[1:]), 'Audio prefix differs across reads'
    missing=set(range(first+prefix,first+150))-set(accepted)
    assert not missing, ('Boundary sectors not recovered',sorted(missing))
    # Drive firmware may change scrambling and alignment at different points on
    # different reads. If the supplemental byte streams differ, require every
    # recovered sector to match in at least two separately acquired streams.
    # Never fill a missing sector from a single observation in that case.
    if not supplemental_identical:
        insufficient=[a for a in range(first+prefix,first+150) if len(support[a])<2]
        assert not insufficient, ('Boundary sectors lack independent agreement',insufficient)
    normalized=data[0][:prefix*2352]+b''.join(accepted[a] for a in range(first+prefix,first+150))
    assert len(normalized)==size
    return normalized, {'complete':True,'first_fad':first,'sectors':150,'identical_prefix_sectors':prefix,
        'edc_and_both_ecc_validated_sectors':150-prefix,'sha256':hashlib.sha256(normalized).hexdigest(),
        'sources':{name:hashlib.sha256(d).hexdigest() for name,d in sources.items()},
        'two_supplemental_reads_identical':supplemental_identical,
        'minimum_valid_sector_source_agreement':min((len(support[a]) for a in accepted),default=None),
        'valid_sector_sources':{str(a):sorted(names) for a,names in support.items()},'evidence':evidence}

def audit(root, plans):
    tocraw=(root/'toc.bin').read_bytes(); assert len(tocraw)==816
    coverage=[]
    for area in range(2):
        toc=struct.unpack_from('<102I',tocraw,area*408)
        first,last=(toc[99]>>16)&255,(toc[100]>>16)&255
        start,end=toc[first-1]&0xffffff,toc[101]&0xffffff
        part=sorted((p for p in plans if p['session']==area),key=lambda p:p['first']);cursor=start
        for p in part:
            assert p['first']==cursor, ('TOC hole/overlap',area,cursor,p['first'])
            cursor+=p['sectors'];assert (root/p['filename']).stat().st_size==p['bytes']
        assert cursor==end and [p['id'] for p in part if not p['gap']]==list(range(first,last+1))
        coverage.append({'area':area,'first_fad':start,'leadout_fad':end,'complete_coverage':True})
    tracks=[p for p in plans if not p['gap']]
    lines=(root/'disc.gdi').read_text().splitlines();assert int(lines[0])==len(tracks) and len(lines)==len(tracks)+1
    for line,p in zip(lines[1:],tracks):
        assert line==f"{p['id']} {p['nominal']-150} {p['type']} {p['sector_size']} {p['filename']} 0"
    def read_lba(lba, size):
        out=bytearray()
        while size:
            p=next(p for p in tracks if p['type']==4 and p['first']-150<=lba<p['first']-150+p['sectors'])
            offset=(lba-p['first']+150)*2048;n=min(size,p['bytes']-offset)
            with (root/p['filename']).open('rb') as f: f.seek(offset);chunk=f.read(n)
            assert len(chunk)==n;out.extend(chunk);size-=n;lba+=n//2048
        return bytes(out)
    high=next(p for p in tracks if p['session']==1 and p['type']==4)
    pvd=read_lba(high['first']-150+16,2048);assert pvd[:7]==b'\x01CD001\x01'
    volume=pvd[40:72].decode('ascii').strip()
    directory=read_lba(struct.unpack_from('<I',pvd,158)[0],struct.unpack_from('<I',pvd,166)[0]);entries=[];pos=0
    while pos<len(directory):
        n=directory[pos]
        if not n:pos=(pos//2048+1)*2048;continue
        assert n>=34 and pos+n<=len(directory)
        rec=directory[pos:pos+n];ident=rec[33:33+rec[32]]
        if ident not in (b'\0',b'\1'):entries.append({'name':ident.decode('ascii','replace'),'lba':struct.unpack_from('<I',rec,2)[0],'bytes':struct.unpack_from('<I',rec,10)[0]})
        pos+=n
    ip=read_lba(high['first']-150,2048);bootname=ip[0x60:0x70].decode('ascii').strip(' \x00')
    boot=next(e for e in entries if e['name'].split(';')[0].upper()==bootname.upper())
    boot=dict(boot);boot['sha256']=hashlib.sha256(read_lba(boot['lba'],boot['bytes'])).hexdigest()
    return {'coverage':coverage,'tracks':len(tracks),'preserved_gap_files':sum(p['gap'] for p in plans),
            'saved_bytes':sum(p['bytes'] for p in plans),'gdi_layout_ok':True,'volume':volume,'boot_file':boot,'root_directory_entries':len(entries)}

def canonicalize(root, manifest, started=None):
    root=Path(root);plans=manifest['plans'];results={e['id']:e for e in manifest['results']}
    baseplans=[p for p in plans if p['id']<200]
    boundaries=[];normalized={}
    for p in plans:
        if not 200<=p['id']<300:continue
        track=p['id']-200;original=next(q for q in baseplans if q['id']==track)
        second=next(q for q in plans if q['id']==track+300)
        assert p['first']==second['first']==original['first']+original['sectors']-150
        with (root/original['filename']).open('rb') as f:f.seek(-352800,2);bulk=f.read()
        sources={'bulk':bulk,'single_1':(root/p['filename']).read_bytes(),'single_2':(root/second['filename']).read_bytes()}
        tail,report=normalize_tail(sources,p['first']);normalized[track]=tail
        report['track']=track;boundaries.append(report)
    out=root/'verified';out.mkdir(exist_ok=False)
    finalresults=[]
    for p in baseplans:
        source=root/p['filename'];dest=out/p['filename'];before=results[p['id']]
        if p['id'] in normalized:
            with source.open('rb') as src,dest.open('xb') as dst:
                remaining=p['bytes']-352800
                while remaining:
                    b=src.read(min(1048576,remaining));assert b;dst.write(b);remaining-=len(b)
                dst.write(normalized[p['id']])
        else:os.link(source,dest)
        after=file_hash(dest);assert after['bytes']==p['bytes']
        e={'id':p['id'],'file':p['filename'],**after,'disk_readback_ok':True}
        if p['id'] in normalized:e['boundary_normalization']=next(b for b in boundaries if b['track']==p['id']);e['original_bulk_device_crc32']=before['device_crc32']
        elif 'composite_sources' in before:
            assert after['sha256']==before['sha256'] and after['crc32']==before['crc32']
            e['composite_sources']=before['composite_sources'];e['whole_stream_device_crc_available']=False
        else:assert after['sha256']==before['sha256'] and after['crc32']==before['device_crc32'];e['device_crc32']=before['device_crc32'];e['logical_crc_ok']=True
        finalresults.append(e)
    (out/'toc.bin').write_bytes((root/'toc.bin').read_bytes());(out/'disc.gdi').write_bytes((root/'disc.gdi').read_bytes())
    report=audit(out,baseplans)
    elapsed=time.monotonic()-started if started is not None else None
    final={'complete':True,'seconds_including_all_readback_and_normalization':elapsed,'within_30_minutes':elapsed<=1800 if elapsed is not None else None,
        'plans':baseplans,'results':finalresults,'boundary_checks':boundaries,'audit':report,'original_acquisition':str(root),
        'source_verification':'Completed source streams matched device CRC32 and disk SHA256. Resumed composite tracks list their separately verified segments and overlap. Canonical boundary data is recovered by absolute address with EDC and ECC-P/Q validation; original streams preserved.',
        'independent_legacy_or_database_match':False,'emulator_boot_tested':False}
    (out/'audit.json').write_text(json.dumps(report,indent=2));(out/'manifest.json').write_text(json.dumps(final,indent=2))
    return out,final
