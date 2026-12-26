BENDY KARAOKE FOR FAZBEAR'S HUNT

Lets Bendy understand the words you sing on his karaoke night.
Only the person who hosts needs this. Everybody else installs nothing.
Without it karaoke still works, he just can't tell what you're singing.

INSTALL
1. Close Garry's Mod
2. Unzip everything and start INSTALL.bat. It finds the game by itself and copies about 370 MB, so give it a moment
3. Start Garry's Mod and host as usual. Half a minute later the chat tells you whether it works

If you have the texts of the songs (en.txt and ru.txt) put them next to INSTALL.bat before you start it.

By hand instead: in Steam, right click Garry's Mod, Manage, Browse local files. You see gmod.exe and a folder "garrysmod" there.
Drag the "garrysmod" folder from this zip right next to them and agree to merge. Not into the garrysmod folder!

To check it yourself, host a game and type fh_bendy_status in the console. It should say yes two times.

THE WORDS OF THE SONGS
They aren't in here, you have to put them in yourself. INSTALL.bat does it if they lie next to it. One line of the song per line, saved as UTF-8:
garrysmod\data\fh_bendy\en.txt for the English song, garrysmod\data\fh_bendy\ru.txt for the Russian one.
You can put a time in front of a line, like [00:12.50]. It counts from the start of the full song.

GOOD TO KNOW
- While somebody is on stage, the host's PC listens to what they sing and compares it with the words. Nothing is saved
  and nothing is sent anywhere.
- It needs the 64-bit version of Garry's Mod. In the 32-bit one karaoke works without the words.
- Windows only.
- It uses a few hundred MB of memory while somebody sings and gives them back a few minutes later.
- The two gmsv_fhvoice files are the same ones Aizen uses.
- To remove it, delete gmsv_fhwords_win64.dll and the folder fhwords from garrysmod\lua\bin
- The source code is in the "source" folder. Who made the other parts is written in "licences".


КАРАОКЕ БЕНДИ (FAZBEAR'S HUNT)

С этими файлами Бенди понимает слова, которые вы поёте на его вечере караоке.
Они нужны только тому, кто хостит. Остальным ничего ставить не надо.
Без них караоке тоже работает, просто он не понимает, что вы поёте.

УСТАНОВКА
1. Закрой Garry's Mod
2. Распакуй всё и запусти INSTALL.bat. Он сам найдёт игру и скопирует примерно 370 МБ, так что подожди немного
3. Запусти Garry's Mod и хости как обычно. Через полминуты в чате будет написано, работает ли это

Если у тебя есть тексты песен (en.txt и ru.txt), положи их рядом с INSTALL.bat перед запуском.

Или вручную: в Steam правой кнопкой по Garry's Mod, Управление, Просмотреть локальные файлы. Там лежит gmod.exe и папка "garrysmod".
Перетащи папку "garrysmod" из архива прямо рядом с ними и согласись на объединение. Не внутрь папки garrysmod!

Проверить самому: запусти игру и напиши fh_bendy_status в консоль. Там должно быть два раза yes.

СЛОВА ПЕСЕН
Их здесь нет, их надо добавить самому. INSTALL.bat сделает это, если они лежат рядом с ним. Одна строчка песни на строку, кодировка UTF-8:
garrysmod\data\fh_bendy\en.txt для английской песни, garrysmod\data\fh_bendy\ru.txt для русской.
Перед строчкой можно поставить время, например [00:12.50]. Оно считается от начала всей песни.

ВАЖНО ЗНАТЬ
- Пока кто-то на сцене, компьютер хоста слушает, что он поёт, и сравнивает со словами. Ничего не сохраняется
  и никуда не отправляется.
- Нужна 64-битная версия Garry's Mod. В 32-битной караоке работает без слов.
- Только Windows.
- Пока кто-то поёт, это занимает несколько сотен МБ памяти. Через пару минут она освобождается.
- Два файла gmsv_fhvoice те же самые, что у Айзена.
- Чтобы удалить, удали gmsv_fhwords_win64.dll и папку fhwords из garrysmod\lua\bin
- Исходный код лежит в папке "source". Кто сделал остальные части, написано в папке "licences".
