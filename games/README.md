# Каталог DOS-игр

## Jogo da Velha — 8086

![Иллюстрация поля крестиков-ноликов](images/jogo-da-velha.png)

Крестики-нолики Рафаэла Сангвини Колагросси в текстовом режиме. Доступна
партия вдвоём или против компьютера. В DOS Station ввод и вывод игры идут
через COM1.

Проверена партия вдвоём до победы X и возврат в оболочку на QEMU `486` и
`qemu32`. Контрольный `JOGO.EXE` собран без изменений из исходника автора
под MIT. Допустимо собрать свою копию из той же ревизии.
[Исходник и лицензия автора](https://github.com/rsanguini/jogo-da-velha-assembly/tree/8b81ecc947491b350b3c1877455e69658305a6fc) · [Загрузка архива исходника](https://github.com/rsanguini/jogo-da-velha-assembly/archive/8b81ecc947491b350b3c1877455e69658305a6fc.zip)

## Hangman 1.05

![Иллюстрация головоломки с буквами](images/hangman.png)

Классическая игра на угадывание слов с несколькими словарями. Mateusz Viste
распространяет DOS-версию под GPL. При проверке архивной версии от 2007 года
загрузчик запустил её в VM86, после чего выполнение завершилось гостевой
ошибкой. Игра остаётся кандидатом для расширения DOS-совместимости.
[Репозиторий FreeDOS и сведения о лицензии](https://ibiblio.org/pub/micro/pc-stuff/freedos/files/repositories/latest/html/fr/games/hangman/20250409.9/index.html) · [Загрузка Hangman 1.05](https://www.ibiblio.org/pub/micro/pc-stuff/freedos/files/games/hangman/hangman1_05.zip)

Иллюстрации сделаны для каталога DOS Station по мотивам правил игр и
распространяются по лицензии проекта.
