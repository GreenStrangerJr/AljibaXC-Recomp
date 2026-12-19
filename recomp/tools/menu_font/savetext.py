# The save messages texture (gl_pack.res save00): each language's lines (y of the
# 14-pixel cell, text). The notice is drawn from rows 0-71, the "not enough space"
# message from rows 72-113.
LINES={
'en':[(8,"This game has an autosave feature."),(22,"While the Memory Stick DuoTM access indicator is flashing,"),
      (36,"please do not turn off the power"),(50,"or remove the Memory Stick™."),
      (79,"There is not enough space on the Memory StickTM."),(93,"The game requires 544 kb of free memory to save.")],
'fr':[(8,"Ce jeu dispose d'une sauvegarde automatique."),(22,"Lorsque l'indicateur d'accès Memory StickDuo™"),
      (36,"clignote veuillez ne pas éteindre"),(50,"la console ni retirer la Memory Stick™."),
      (79,"Espace insuffisant sur la Memory Stick™. Le jeu"),(93,"a besoin de 544 Ko despace libre pour sauvegarder."),(115,"Sauvegarder ? Oui Non")],
'ge':[(8,"Das Spiel nutzt die Autospeichern-"),(22,"Funktion. Gerät bei blinkender"),
      (36,"Memory StickDuo™ -Kontroll-Leuchte nicht ausschalten"),(50,"und Memory StickTM nicht entfernen."),
      (79,"Nicht genügend Platz auf dem Memory Stick™."),(93,"Das Spiel erfordert 544 KB freien Speicher.")],
'it':[(8,"Funzione salv. automatica attiva."),(22,"Se l'indicatore di spia accesso Memory Stick Duo™ lampeggia,"),
      (36,"non spegnere la console né"),(50,"rimuovere il Memory StickTM."),
      (79,"Spazio insufficiente sul Memory Stick™."),(93,"Il salvataggio richiede 544 kb di spazio libero."),(114,"Salvare? Sì No")],
'sp':[(16,"Este juego tiene autoguardado."),(30,"Mientras parpadee el indicador de acceso Memory Stick Duo™,"),
      (44,"no apagues la consola ni extraigas la Memory StickTM."),
      (79,"No hay espacio suficiente en la Memory StickTM."),(93,"El juego necesita 544KB de espacio libre.")],
}
NEW={   # (notice lines, space-message lines)
'en':(["=8","Do not close the game while it is saving."],
      ["There is not enough free disk space.","The game requires 544 kb of free space to save."]),
'fr':(["=8","Ne quittez pas le jeu pendant la sauvegarde."],
      ["Espace disque insuffisant. Le jeu","=93"]),
'ge':(["=8","Funktion. Spiel beim Speichern","nicht beenden."],
      ["Nicht genügend Platz auf dem Datenträger.","=93"]),
'it':(["=8","Non chiudere il gioco durante il salvataggio."],
      ["Spazio insufficiente sul disco.","=93"]),
'sp':(["=16","No cierres el juego mientras se guarda."],
      ["No hay espacio suficiente en el disco.","=93"]),
}
