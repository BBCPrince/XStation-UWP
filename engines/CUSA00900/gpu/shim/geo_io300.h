/* SPDX-License-Identifier: GPL-2.0-or-later */
#define XS_GEO_MAX (112u*1024u)
static int xs_geo_path(char *path,size_t len,int temp){
    const char* dir=runtime_file_user_dir();
    if(!dir||!*dir)return 0;
    const int n=snprintf(path,len,"%s\\xs-bb-geometry-v1.bin%s",dir,temp?".tmp":"");
    return n>0&&(size_t)n<len;
}
unsigned xs_geo_read(void* data,unsigned size){
    char path[1024];
    if(size>XS_GEO_MAX||!xs_geo_path(path,sizeof(path),0))return 0;
    FILE* f=fopen(path,"rb");
    if(!f)return 0;
    unsigned count=0;
    if(!fseek(f,0,SEEK_END)){
        long length=ftell(f);
        if(length>0 && (unsigned long)length<=size){
            if(!data)count=(unsigned)length;
            else if((unsigned long)length==size && !fseek(f,0,SEEK_SET) &&
                    fread(data,1,size,f)==size && fgetc(f)==EOF && !ferror(f))count=size;
        }
    }
    fclose(f);
    return count;
}
int xs_geo_write(const void* data,unsigned size){
    char path[1024],temp[1024];
    if(!data||!size||size>XS_GEO_MAX||!xs_geo_path(path,sizeof(path),0)||!xs_geo_path(temp,sizeof(temp),1))return 0;
    FILE* f=fopen(temp,"wb");if(!f)return 0;
    const int ok=fwrite(data,1,size,f)==size;
    if(fclose(f)==0 && ok && MoveFileExA(temp,path,MOVEFILE_REPLACE_EXISTING))return 1;
    remove(temp);
    return 0;
}
