// SPDX-License-Identifier: LGPL-3.0-or-later
using System.Runtime.InteropServices;
using System.Security.Cryptography;

public static class PtImport
{
    [UnmanagedCallersOnly(EntryPoint = "PtCopyGame")]
    public static unsafe int Copy(char* file, char* emptyOutput)
    {
        try
        {
            if (file == null || emptyOutput == null) return 1;
            var path = new string(file);
            var folder = new string(emptyOutput);
            if (!Directory.Exists(folder) || Directory.EnumerateFileSystemEntries(folder).Any()) return 2;
            using var input = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            if (input.Length != 1345257472 || Convert.ToHexString(SHA256.HashData(input)) != "9547490AE0F629B91A595A45E168CB3CD664F3176994D77B596E5B642E1B150D") return 3;
            PT.PkgExtract.Extraction.Run(path,folder,_ => {});
            foreach(var pair in new Dictionary<string,string> {
                {"chunk1.psarc","F3CF67EF215065DF01619FB0B3FD03FBA7F465752AC4107E485DD0EA9DDA41EF"}, {"pathid_list_ps4.bin","6B4641BAFE18F785229500454C5D44CBA04CC1302FD8E187C53047A04D2633D0"}, {"texture.qar","436BB79D9D47DF685423A9AFAED89A8BE5E88A938347DD18E63E94398C6ED9B0"}
            }){
                using var f=File.OpenRead(Path.Combine(folder,pair.Key));
                if(Convert.ToHexString(SHA256.HashData(f)) != pair.Value) return 4;
            }
            return 0;
        }
        catch(IOException) {return 5;}
        catch(UnauthorizedAccessException) {return 6;}
        catch(Exception) {return 7;}
    }
}
