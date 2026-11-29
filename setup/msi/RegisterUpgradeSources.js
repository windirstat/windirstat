var settings = Session.Property("CustomActionData").split("|");
var detected = ";" + settings[2].toUpperCase() + ";";
var installer = new ActiveXObject("WindowsInstaller.Installer");
var related = new Enumerator(installer.RelatedProducts(settings[0]));
var machineContext = 4;
var urlSource = 2;

function hasOriginalPackage(product, name)
{
    var packageCode = product.InstallProperty("PackageCode").toUpperCase();
    var directories = new Enumerator(product.Sources(1));
    for (; !directories.atEnd(); directories.moveNext())
    {
        try
        {
            var database = installer.OpenDatabase(directories.item() + name, 0);
            if (database.SummaryInformation(0).Property(9).toUpperCase() == packageCode) return true;
        }
        catch (error)
        {
            // The source may have moved or the file may no longer be an MSI.
        }
    }
    return false;
}

for (; !related.atEnd(); related.moveNext())
{
    var code = related.item();
    if (detected.indexOf(";" + code.toUpperCase() + ";") < 0) continue;

    try
    {
        var installed = new Enumerator(installer.ProductsEx(code, "", machineContext));
        if (installed.atEnd()) continue;

        var product = installed.item();
        var version = product.InstallProperty("VersionString");
        if (!/^\d+\.\d+\.\d+$/.test(version)) continue;

        product.SourceListAddSource(urlSource, settings[1] + version + "/", 0);

        // MSI uses one filename for every source. Prefer a matching local MSI, then the GitHub asset name.
        var name = product.SourceListInfo("PackageName");
        var match = /^WinDirStat-(?:(\d+\.\d+\.\d+)-)?(x86|x64|arm64|arm)\.msi$/i.exec(name);
        if (!match || (match[1] && match[1] != version) || hasOriginalPackage(product, name)) continue;

        var suffix = match[2].toLowerCase() + ".msi";
        var websiteName = "WinDirStat-" + version + "-" + suffix;
        if (match[1])
        {
            product.SourceListInfo("PackageName") = "WinDirStat-" + suffix;
        }
        else if (hasOriginalPackage(product, websiteName))
        {
            product.SourceListInfo("PackageName") = websiteName;
        }
    }
    catch (error)
    {
        var record = installer.CreateRecord(2);
        record.StringData(0) = "WinDirStat could not register download sources for [1]. [2]";
        record.StringData(1) = code;
        record.StringData(2) = error.description;
        Session.Message(0x04000000, record);
    }
}
