#ifndef TOOLBAR_H
#define TOOLBAR_H

void createToolbar();
void toolbarCommand(int command);
void toolbarApplyTheme(void);
void toolbarApplyLanguage(void);
LRESULT toolbarCustomDraw(NMHDR* nmhdr);
void onUpButtonClick();
void onCopyButtonClick();
void onCutButtonClick();
void onPasteButtonClick();
void onDeleteButtonClick();
void onNewFolderButtonClick();
void onNewFileButtonClick();

#endif