#!/usr/bin/env python3
# Laver admx/OneSFTP.admx + sprogfiler (en-US, da-DK) til gruppepolitik/Intune.
# Navnene på værdierne er de samme som i settings.ini og i enterprise.c (POL[] og SPOL[]).
import os
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'admx')
# (navn, kategori, type, da-titel, en-titel, da-forklaring, en-forklaring, ekstra)
B, E, D, T = 'bool', 'enum', 'dec', 'text'
P = [
 ('StrongCrypto','Sec',B,'Kun stærk kryptografi (SSH)','Strong cryptography only (SSH)','Afviser SHA1, CBC og DSA ved SSH/SFTP.','Rejects SHA1, CBC and DSA for SSH/SFTP.',None),
 ('AllowTls13','Sec',B,'Tillad TLS 1.3','Allow TLS 1.3','Bruger TLS 1.3, når serveren kan (ellers TLS 1.2).','Uses TLS 1.3 when the server supports it (otherwise TLS 1.2).',None),
 ('Tls13Only','Sec',B,'Kun TLS 1.3','TLS 1.3 only','FTPS, WebDAV, S3 og Azure må kun bruge TLS 1.3.','FTPS, WebDAV, S3 and Azure may only use TLS 1.3.',None),
 ('StrictRevocation','Sec',B,'Streng kontrol af tilbagekaldte certifikater','Strict certificate revocation check','Afvis certifikater, hvis tilbagekaldelsesstatus ikke kan kontrolleres.','Reject certificates whose revocation status cannot be checked.',None),
 ('StrictHost','Sec',B,'Streng værtskontrol','Strict host checking','Afvis servere, der ikke er godkendt før.','Reject servers that have not been approved before.',None),
 ('WarnPlain','Sec',B,'Advar før ukrypteret login','Warn before unencrypted login','Advarsel før login over FTP uden TLS eller http.','Warning before logging in over FTP without TLS or http.',None),
 ('BlockPlain','Sec',B,'Bloker ukrypterede forbindelser','Block unencrypted connections','FTP uden TLS, http og TFTP kan ikke bruges.','FTP without TLS, http and TFTP cannot be used.',None),
 ('PasvControlIp','Sec',B,'FTP: data kun til serverens egen IP','FTP: data only to the server\'s own IP','Beskytter mod FTP bounce.','Protects against FTP bounce.',None),
 ('MarkOfTheWeb','Sec',B,'Marker downloadede filer (SmartScreen)','Mark downloaded files (SmartScreen)','Sætter Mark of the Web på hentede filer.','Sets Mark of the Web on downloaded files.',None),
 ('ExeDownload','Sec',E,'Hentede programfiler','Downloaded program files','Hvad der sker ved download af .exe, .ps1, .bat osv.','What happens when downloading .exe, .ps1, .bat etc.',[('0','Tillad','Allow'),('1','Advar','Warn'),('2','Bloker','Block')]),
 ('ClearHistory','Sec',B,'Ryd historik ved lukning','Clear history on exit','Glem de seneste mapper, når OneSFTP lukkes.','Forget recent folders when OneSFTP closes.',None),
 ('NeverSavePass','Sec',B,'Gem aldrig adgangskoder','Never save passwords','Brugeren skal skrive koden ved hver forbindelse.','The user must type the password for every connection.',None),
 ('LockOnWinLock','Sec',B,'Lås, når Windows låses','Lock when Windows locks','Lås OneSFTP, når Windows låses eller går i dvale (se også "Når Windows låses").','Lock OneSFTP when Windows locks or sleeps (see also "When Windows locks").',None),
 ('WinLockMode','Sec',E,'Når Windows låses','When Windows locks','Skærmlås lader overførsler køre videre; Afbryd alt lukker forbindelserne og glemmer master-adgangskoden.','Screen lock lets transfers continue; Disconnect everything closes the connections and forgets the master password.',[('0','Skærmlås – overførsler fortsætter','Screen lock – transfers continue'),('1','Afbryd alt','Disconnect everything')]),
 ('ScreenLockMinutes','Sec',D,'Skærmlås efter inaktivitet (minutter)','Screen lock after inactivity (minutes)','Låser skærmen; overførsler kører videre. 0 = aldrig. Højst 1440.','Locks the screen; transfers continue. 0 = never. At most 1440.',(0,1440)),
 ('ScreenLockAuth','Sec',E,'Skærmlås: lås op med','Screen lock: unlock with','Findes den valgte måde ikke, bruges den næste, der findes.','If the chosen method is not available, the next available one is used.',[('0','Windows Hello','Windows Hello'),('1','Master-adgangskoden','The master password'),('2','Egen låsekode','Own lock code')]),
 ('IdleMinutes','Sec',D,'Afbryd/lås efter inaktivitet (minutter)','Disconnect/lock after inactivity (minutes)','0 = aldrig. Højst 1440.','0 = never. At most 1440.',(0,1440)),
 ('CaptureProtect','Sec',B,'Beskyt mod skærmoptagelse','Protect against screen capture','Kodevinduer kan ikke optages eller deles.','Password windows cannot be captured or shared.',None),
 ('ClipboardClear','Sec',B,'Ryd udklipsholderen','Clear the clipboard','Ryd udklipsholderen 30 sek. efter "Kopiér sti".','Clear the clipboard 30 s after "Copy path".',None),
 ('MicrosoftDllsOnly','Sec',B,'Kun DLL\'er fra Microsoft','Microsoft DLLs only','Bloker fremmede DLL\'er i OneSFTP (gælder fra næste start).','Block foreign DLLs in OneSFTP (from next start).',None),
 ('ExtraHardening','Sec',B,'Ekstra hærdning','Extra hardening','ACG, EAF/IAF, streng håndtagskontrol m.m. (gælder fra næste start).','ACG, EAF/IAF, strict handle checks etc. (from next start).',None),
 ('TransferLog','Sec',B,'Overførselslog','Transfer log','Log over upload, download, omdøbning og sletning.','Log of uploads, downloads, renames and deletions.',None),
 ('LogToDisk','Sec',B,'Programlog på disken','Program log on disk','Gem onesftp.log mellem starter.','Keep onesftp.log between starts.',None),
 ('EventLog','Sec',B,'Revisionslog til Windows\' hændelseslog','Audit log to the Windows event log','Logins, overførsler og sikkerhedshændelser skrives til hændelsesloggen (Program, kilde OneSFTP).','Logins, transfers and security events are written to the event log (Application, source OneSFTP).',None),
 ('UploadPermMode','Sec',E,'Rettigheder ved upload','Permissions on upload','','',[('0','Serverens standard','Server default'),('1','Faste rettigheder','Fixed permissions'),('2','Bevar fra kilden','Keep from source')]),
 ('UpdateCheck','Sys',B,'Søg efter opdateringer','Check for updates','Spørg knuds.net én gang i døgnet om en ny version.','Ask knuds.net once a day for a new version.',None),
 ('AutoBackup','Sys',B,'Automatisk backup','Automatic backup','Backup af indstillinger og forbindelser ved ændring (10 seneste).','Back up settings and connections on change (10 most recent).',None),
 ('DataDir','Sys',T,'Datamappe','Data folder','Mappe til indstillinger og forbindelser, fx %USERPROFILE%\\OneSFTP eller H:\\OneSFTP. Miljøvariabler udfoldes. Eksisterende data i AppData kopieres første gang.','Folder for settings and connections, e.g. %USERPROFILE%\\OneSFTP or H:\\OneSFTP. Environment variables are expanded. Existing data in AppData is copied the first time.','expand'),
 ('DefaultsFile','Sys',T,'Fælles standarder (fil)','Shared defaults (file)','Sti til en standardfil lavet med Indstillinger → System → Organisation → "Lav standardfil". Kan kun stramme sikkerheden.','Path to a defaults file made with Settings → System → Organisation → "Create defaults file". Can only tighten security.','expand'),
 ('Language','Gen',E,'Sprog','Language','','',[('auto','Automatisk (følg Windows)','Automatic (follow Windows)'),('da','Dansk','Danish'),('de','Tysk','German'),('en','Engelsk','English')]),
 ('Editor','Gen',T,'Editor til F4','Editor for F4','Programmet, der åbner filer med F4.','The program that opens files with F4.',None),
 ('Theme','Gen',E,'Tema','Theme','','',[('0','Lyst','Light'),('1','Mørkt','Dark'),('2','Høj kontrast','High contrast'),('3','Egne farver','Custom colours')]),
 ('DateFormat','Gen',E,'Datoformat','Date format','','',[('0','Dansk (dd-mm-åååå)','Danish (dd-mm-yyyy)'),('1','ISO (åååå-mm-dd)','ISO (yyyy-mm-dd)'),('2','Som Windows','As Windows')]),
 ('ConfirmDelete','Gen',B,'Bekræft før sletning','Confirm before deleting','','',None),
 ('ConfirmOverwrite','Gen',B,'Spørg før overskrivning','Ask before overwriting','','',None),
 ('ShowHidden','Gen',B,'Vis skjulte filer','Show hidden files','','',None),
 ('KeepTime','Gen',B,'Bevar tidsstempler','Keep timestamps','','',None),
 ('Recycle','Gen',B,'Slet til papirkurven','Delete to Recycle Bin','','',None),
 ('Toolbar','Gen',B,'Ikonlinje','Icon bar','Slået til: ikonlinjen vises og kan ikke skjules. Slået fra: ikonlinjen er slået fra og kan ikke slås til.','Enabled: the icon bar is shown and cannot be hidden. Disabled: the icon bar is off and cannot be turned on.',None),
 ('ToolbarLocked','Gen',B,'Lås knapperne på ikonlinjen','Lock the icon bar buttons','Brugeren kan ikke tilføje, flytte, omdøbe eller slette knapper.','The user cannot add, move, rename or delete buttons.',None),
 ('ToolbarBlockPrograms','Sec',B,'Start aldrig programfiler fra ikonlinjen','Never start program files from the icon bar','Knapper med .exe, .bat, .cmd, .ps1, .vbs, .js, .msi, .lnk osv. kan ikke startes. Slået fra skal hver start stadig bekræftes med fuld sti.','Buttons with .exe, .bat, .cmd, .ps1, .vbs, .js, .msi, .lnk etc. cannot be started. When disabled, every start must still be confirmed with the full path.',None),
 ('ConnPanel','Con',E,'Panel til nye forbindelser','Panel for new connections','','',[('0','Højre','Right'),('1','Venstre','Left'),('2','Det aktive','The active one')]),
 ('ConnTimeout','Con',D,'Tidsgrænse for at forbinde (sek.)','Connection time limit (s)','5–120.','5–120.',(5,120)),
 ('KeepaliveSec','Con',D,'Livstegn (sek.)','Keepalive (s)','0 = fra, ellers 10–3600.','0 = off, otherwise 10–3600.',(0,3600)),
 ('LimitUpKB','Con',D,'Maks. upload (KB/s)','Max. upload (KB/s)','0 = ubegrænset.','0 = unlimited.',(0,1000000)),
 ('LimitDownKB','Con',D,'Maks. download (KB/s)','Max. download (KB/s)','0 = ubegrænset.','0 = unlimited.',(0,1000000)),
]
CAT = {'Sec':('Sikkerhed','Security'),'Gen':('Generelt','General'),'Con':('Forbindelse','Connection'),'Sys':('System','System')}
def esc(s): return s.replace('&','&amp;').replace('<','&lt;').replace('>','&gt;').replace('"','&quot;')
pol=[]
for n,c,t,dt,et,dd,ed,x in P:
    head=f'    <policy name="{n}" class="Both" displayName="$(string.{n})" explainText="$(string.{n}_Help)" key="Software\\Policies\\OneSFTP"'
    if t==B:
        pol.append(head+f' valueName="{n}">\n      <parentCategory ref="Cat{c}" />\n      <supportedOn ref="SUPPORTED_Win10" />\n      <enabledValue><decimal value="1" /></enabledValue>\n      <disabledValue><decimal value="0" /></disabledValue>\n    </policy>')
    elif t==E:
        items=''.join(f'\n          <item displayName="$(string.{n}_{v})"><value>{"<string>"+v+"</string>" if not v.isdigit() else "<decimal value=\""+v+"\" />"}</value></item>' for v,_,_ in x)
        pol.append(head+f' presentation="$(presentation.{n})">\n      <parentCategory ref="Cat{c}" />\n      <supportedOn ref="SUPPORTED_Win10" />\n      <elements>\n        <enum id="{n}" valueName="{n}" required="true">{items}\n        </enum>\n      </elements>\n    </policy>')
    elif t==D:
        pol.append(head+f' presentation="$(presentation.{n})">\n      <parentCategory ref="Cat{c}" />\n      <supportedOn ref="SUPPORTED_Win10" />\n      <elements>\n        <decimal id="{n}" valueName="{n}" minValue="{x[0]}" maxValue="{x[1]}" required="true" />\n      </elements>\n    </policy>')
    else:
        ex=' expandable="true"' if x=='expand' else ''
        pol.append(head+f' presentation="$(presentation.{n})">\n      <parentCategory ref="Cat{c}" />\n      <supportedOn ref="SUPPORTED_Win10" />\n      <elements>\n        <text id="{n}" valueName="{n}" required="true"{ex} maxLength="259" />\n      </elements>\n    </policy>')
cats='\n'.join(f'    <category name="Cat{k}" displayName="$(string.Cat{k})">\n      <parentCategory ref="CatOneSFTP" />\n    </category>' for k in CAT)
admx=f'''<?xml version="1.0" encoding="utf-8"?>
<!-- OneSFTP – skabelon til gruppepolitik/Intune. Lavet af tools/lav-admx.py. Værdierne skrives til
     HKLM/HKCU\\Software\\Policies\\OneSFTP og låser de tilsvarende felter i OneSFTP. -->
<policyDefinitions xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" revision="1.0" schemaVersion="1.0" xmlns="http://schemas.microsoft.com/GroupPolicy/2006/07/PolicyDefinitions">
  <policyNamespaces>
    <target prefix="onesftp" namespace="KnudKjolhedePetersen.Policies.OneSFTP" />
    <using prefix="windows" namespace="Microsoft.Policies.Windows" />
  </policyNamespaces>
  <resources minRequiredRevision="1.0" />
  <supportedOn>
    <definitions>
      <definition name="SUPPORTED_Win10" displayName="$(string.SUPPORTED_Win10)" />
    </definitions>
  </supportedOn>
  <categories>
    <category name="CatOneSFTP" displayName="$(string.CatOneSFTP)" />
{cats}
  </categories>
  <policies>
{chr(10).join(pol)}
  </policies>
</policyDefinitions>
'''
open(os.path.join(OUT,'OneSFTP.admx'),'w',encoding='utf-8').write(admx)
for lang,li,title in (('da-DK',0,'OneSFTP'),('en-US',1,'OneSFTP')):
    strs=[('CatOneSFTP','OneSFTP'),('SUPPORTED_Win10','Windows 10/11, OneSFTP 1.7.3 eller nyere' if li==0 else 'Windows 10/11, OneSFTP 1.7.3 or later')]
    strs+= [(f'Cat{k}',v[li]) for k,v in CAT.items()]
    pres=[]
    for n,c,t,dt,et,dd,ed,x in P:
        strs.append((n,(dt,et)[li]))
        h=(dd,ed)[li]
        lock=' Indstillingen låses i OneSFTP.' if li==0 else ' The setting is locked in OneSFTP.'
        strs.append((n+'_Help',(h+lock).strip()))
        if t==E:
            for v,a,b in x: strs.append((f'{n}_{v}',(a,b)[li]))
            pres.append(f'      <presentation id="{n}"><dropdownList refId="{n}" noSort="true">{esc((dt,et)[li])}</dropdownList></presentation>')
        elif t==D:
            pres.append(f'      <presentation id="{n}"><decimalTextBox refId="{n}" defaultValue="{x[0] if n!="ConnTimeout" else 20}">{esc((dt,et)[li])}</decimalTextBox></presentation>')
        elif t==T:
            pres.append(f'      <presentation id="{n}"><textBox refId="{n}"><label>{esc((dt,et)[li])}</label></textBox></presentation>')
    s='\n'.join(f'      <string id="{k}">{esc(v)}</string>' for k,v in strs)
    adml=f'''<?xml version="1.0" encoding="utf-8"?>
<policyDefinitionResources xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" revision="1.0" schemaVersion="1.0" xmlns="http://schemas.microsoft.com/GroupPolicy/2006/07/PolicyDefinitions">
  <displayName>{title}</displayName>
  <description>{title}</description>
  <resources>
    <stringTable>
{s}
    </stringTable>
    <presentationTable>
{chr(10).join(pres)}
    </presentationTable>
  </resources>
</policyDefinitionResources>
'''
    open(os.path.join(OUT,lang,'OneSFTP.adml'),'w',encoding='utf-8').write(adml)
print(len(P),'politikker')
