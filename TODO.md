# TODO

## Export Wwise 0.3.0 — à tester

Les tests automatisés sont passés sur Wwise 2025.1.7.9143. La validation manuelle reste à faire.

- [ ] Tester **Export → Send to Wwise** depuis REAPER (VST3) et en standalone sur une copie du projet.
- [ ] Comparer à l’écoute le preset **Protocol - Tesla Revolver** et son Event Wwise : offsets, variations, filtres, drive, ducking et réverbération.
- [ ] Modifier une banque dans Shooter et un réglage dans Wwise, puis réexporter sous le même nom. Vérifier les conflits, les GUID et l’absence de doublons après réouverture.

## SCULPT 0.3.0 — à tester

- [ ] Tester manuellement le mode **SCULPT** : aucune validation utilisateur n’a encore été faite (génération, mutation, verrous, comparaison, rendu WAV, envoi vers une banque ou vers l’arme).

## FX — à corriger à la prochaine session

- [ ] Le nouveau **système de FX ne s’affiche pas** dans l’interface alors qu’il devrait être présent. Reproduire le problème, vérifier l’accès au bouton/workspace **FX**, puis corriger.
