// SPDX-License-Identifier: GPL-3.0-or-later
// Inspect a native UFS1 extattr slot even on GENERIC without UFS_EXTATTR.
#define _ACL_PRIVATE
#include <sys/types.h>
#include <sys/acl.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

int main(int argc,char **argv){
    assert(argc==3);
    const unsigned long ino=strtoul(argv[2],NULL,10);
    // libc obtains an entry's ACL brand from its aligned owner.
    acl_t record=acl_init(ACL_MAX_ENTRIES);
    assert(record);
    const size_t bytes=sizeof(record->ats_acl);
    FILE *store=fopen(argv[1],"rb");
    assert(store && bytes==4088 && ino>2);
    assert(fseeko(store,24+ino*(12+bytes),SEEK_SET)==0);
    assert(fread(&record->ats_acl,bytes,1,store)==1);
    fclose(store);
    assert(record->ats_acl.acl_maxcnt==ACL_MAX_ENTRIES && record->ats_acl.acl_cnt==5);
    const struct acl_entry *e=&record->ats_acl.acl_entry[0];
    assert(e->ae_id==1234 && e->ae_tag==ACL_USER && e->ae_perm==ACL_READ_DATA);
    assert(e->ae_entry_type==ACL_ENTRY_TYPE_ALLOW && e->ae_flags==ACL_ENTRY_INHERITED);
    record->ats_brand=ACL_BRAND_NFS4;
    char *text=acl_to_text_np(record,NULL,ACL_TEXT_NUMERIC_IDS);
    assert(text);
    puts(text);
    acl_t parsed=acl_from_text(text);
    assert(parsed && acl_cmp_np(record,parsed)==0);
    acl_free(parsed);
    acl_free(record);
    acl_free(text);
    return 0;
}
