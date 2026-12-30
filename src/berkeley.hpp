    // SPDX-License-Identifier: GPL-3.0-or-later
    // 4.2BSD FFS fixed cylinder groups. The field at 856 is fs_cpc,
    // followed by 32 by 8 rotational positions, not new UFS1 flags.
    bool original_geometry()const{
        const u32 tracks=field(164),sectors=field(168),spc=field(172);
        const u32 cpg=field(180),spf=field(124);
        if(!classic||sb.p[208]||sb.p[210]||sb.p[211]||!tracks||!sectors||!spc||u64(tracks)*sectors!=spc||
           spf!=F/512||!cpg||cpg>32||u64(cpg)*spc!=u64(fpg)*spf||
           !field(24)||field(24)%R||field(24)!=align(ceildiv(sectors,spf),R)||
           ipg>2048||ipg%8||ipg%(B/128)||B>8192||F<h.logical_sector_bytes||
           field(1324)!=UINT32_MAX||field(1320)!=UINT32_MAX||
           total>INT32_MAX||fpg%R||h.volume_bytes%h.logical_sector_bytes||
           u64(sblk)*F<2*super||sblk%R||cblk!=sblk+ceildiv(super,F)||
           iblk!=cblk+R||cgbytes>B||cgbytes<984+ceildiv(fpg,8)||
           dblk!=iblk+u64(ipg)*128/F||dblk%R||field(152)!=dblk||
           field(156)!=align(16ull*groups,F)||first_data()>=limit(0)||
           field(40)!=total-first_data()-u64(groups-1)*(dblk-sblk))return false;
        for(u32 g=0;g<groups;g++){
            const auto p=cg(g);
            if(!fixed_group(p)||r16(p+18)!=ipg||base(g)+dblk>=u64(g)*fpg+limit(g)||
               (base(g)-u64(g)*fpg)%R||r16(p+16)>cpg)return false;
        }
        return true;
    }
    // cbtocylno and cbtorpos use the sector within the *group*.
    // Regenerate both native tables from the free-fragment bitmap.
    int rotations(u32 g,bool update)const{
        const u32 spf=field(124),sectors=field(168),spc=field(172),cpg=field(180);
        u32 by_cylinder[32]{},positions[32][8]{};
        for(u32 j=0;j+R<=limit(g);j+=R){
            if(((avail(g)[j/8]>>(j%8))&((1u<<R)-1))!=((1u<<R)-1))continue;
            const u64 sector=u64(j)*spf;
            const u32 cyl=sector/spc,rot=sector%sectors*8/sectors;
            if(cyl>=cpg||cyl>=32||rot>=8)return corrupt;
            ++by_cylinder[cyl];
            if(++positions[cyl][rot]>32767)return unsupported;
        }
        for(u32 j=0;j<32;j++){
            auto sum=cg(g)+84+4*j;
            if(update)w32(sum,by_cylinder[j]);
            else if(r32(sum)!=by_cylinder[j])return corrupt;
            for(u32 k=0;k<8;k++){
                auto cell=cg(g)+212+2*(j*8+k);
                if(update)w16(cell,positions[j][k]);
                else if(r16(cell)!=positions[j][k])return corrupt;
            }
        }
        return ok;
    }
