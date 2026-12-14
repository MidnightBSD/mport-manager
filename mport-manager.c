/*-
 * Copyright (C) 2008, 2016, 2026 Lucas Holt. All rights reserved.
 * 
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 
 * THIS SOFTWARE IS PROVIDED BY AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */

#include <sys/param.h>

#include <gtk/gtk.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <err.h>
#include <string.h>
#include <locale.h>

#include <libutil.h>

#include <mport.h>

#define NAME "MidnightBSD Package Manager"
#define ICONFILE "/usr/local/share/mport/icon.png"
#define MPORT_LOCAL_PKG_PATH "/var/db/mport/downloads"

GtkWidget *window;
GtkWidget *search; /* textboxes */
GtkWidget *tree;
GtkWidget *installedTree;
GtkWidget *updateTree;
GtkWidget *progressBar = NULL;
GtkWidget *logView = NULL;
GtkTextBuffer *logBuffer = NULL;

/*
 * Action buttons that must not be usable while an mport operation is running.
 * The progress and verification callbacks pump the main loop from inside
 * libmport, so without this a second click would re-enter libmport on the
 * same mportInstance.
 */
static GPtrArray *actionWidgets = NULL;
static gboolean operationInProgress = FALSE;

/*
 * libmport has no way to cancel a running operation, so a quit requested
 * mid-operation is deferred: the current libmport call finishes, our own
 * loops stop at their next safe point, and the window closes once the
 * operation ends.
 */
static gboolean quitRequested = FALSE;

mportInstance *mport;

struct available_detail {
	GtkWidget *image; // icon
	GtkWidget *labelVersion;
	GtkWidget *labelName;
	GtkWidget *label; // comment
	GtkWidget *labelLicense;
	GtkWidget *labelType;
	GtkWidget *installButton;
};

struct available_detail detail;

struct stats_detail {
	GtkWidget *labelInstalledPackages;
	GtkWidget *labelDiskSpaceOccupied;
	GtkWidget *labelPackagesAvailable;
};

struct stats_detail stats;

/*
 * Installed Software Tab's selected name
 */
char selectedInstalled[512] = {'\0'};
char selectedInstalledVersion[32] = {'\0'};

enum
{
	TITLE_COLUMN,
	VERSION_COLUMN,
	N_COLUMNS
};

enum
{
	INST_TITLE_COLUMN,
	INST_VERSION_COLUMN,
	INST_FLATSIZE_COLUMN,
	INST_LOCK_STATUS_COLUMN,
	INST_N_COLUMNS
};

enum
{
	UPD_TITLE_COLUMN,
	UPD_VERSION_COLUMN,
	UPD_OS_RELEASE_COLUMN,
	UPD_NEW_VERSION_COLUMN,
	UPD_N_COLUMNS
};

static void reload_installed(void);
static void reload_updates(void);
static void refresh_stats(void);
static void do_search(void);
static void button_clicked(const GtkButton *button, const GtkWindow *parent);
static void reset_search_button_clicked(GtkButton *button, GtkWindow *parent);
static void update_button_clicked(GtkButton *button, GtkWindow *parent);
static void install_button_clicked(GtkButton *button, GtkWidget *parent);
static void installed_delete_button_clicked(GtkButton *button, GtkWidget *parent);
static void msgbox(GtkWindow *parent, const char * msg);
static void msgbox_modal(GtkWindow *parent, const char *title, const char *button_label, const char *msg);
static bool msgbox_bool(GtkWindow *parent, const char *msg, const char *yes, const char *no, int def);
static GtkWidget *create_log_view(void);
static void append_log_message(const char *msg);
static void cut_clicked (GtkButton *, GtkEditable *);
static void copy_clicked (GtkButton *, GtkEditable *);
static void paste_clicked (GtkButton *, GtkEditable *);
static int msgbox_select(GtkWindow *parent, const char *msg, mportIndexEntry **choices, int def);
static void setup_tree(void);
static void create_installed_tree(void);
static void maintenance_autoremove_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_clean_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_verify_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_verify_dependencies_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_mirror_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_install_file_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_import_clicked(GtkButton *button, GtkWindow *parent);
static void maintenance_export_clicked(GtkButton *button, GtkWindow *parent);
static void installed_audit_button_clicked(GtkButton *button, GtkWidget *parent);
static void installed_update_button_clicked(GtkButton *button, GtkWidget *parent);
static void installed_annotations_button_clicked(GtkButton *button, GtkWidget *parent);
static void on_import_response(GtkNativeDialog *dialog, int response_id, gpointer user_data);

static void
installed_only_item_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer user_data)
{
	GtkWidget *label = gtk_label_new(NULL);
	gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
	gtk_list_item_set_child(item, label);
}

static void
installed_only_item_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer user_data)
{
	GtkStringObject *value = GTK_STRING_OBJECT(gtk_list_item_get_item(item));
	gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(item)),
	                   gtk_string_object_get_string(value));
}

static void
show_installed_only(void)
{
	GtkStringList *names = gtk_string_list_new(NULL);
	mportPackageMeta **packages = NULL;
	if (mport_pkgmeta_list(mport, &packages) != MPORT_OK) {
		fprintf(stderr, "Unable to list installed packages: %s\n", mport_err_string());
		if (packages != NULL)
			mport_pkgmeta_vec_free(packages);
	} else if (packages != NULL) {
		for (mportPackageMeta **package = packages; *package != NULL; package++) {
			gchar *label = g_strdup_printf("%s  %s",
			    (*package)->name ? (*package)->name : "",
			    (*package)->version ? (*package)->version : "");
			gtk_string_list_append(names, label);
			g_free(label);
		}
		mport_pkgmeta_vec_free(packages);
	}

	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	g_signal_connect(factory, "setup", G_CALLBACK(installed_only_item_setup), NULL);
	g_signal_connect(factory, "bind", G_CALLBACK(installed_only_item_bind), NULL);
	GtkSelectionModel *selection = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(names)));
	GtkWidget *list = gtk_list_view_new(selection, factory);
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
	gtk_widget_set_vexpand(scroll, TRUE);

	GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	GtkWidget *warning = gtk_label_new(
	    "Current package index unavailable. Installed packages are shown below. "
	    "Installation and upgrades are disabled until a current repository index is available.");
	gtk_label_set_wrap(GTK_LABEL(warning), TRUE);
	gtk_label_set_xalign(GTK_LABEL(warning), 0.0f);
	gtk_widget_set_margin_start(warning, 12);
	gtk_widget_set_margin_end(warning, 12);
	gtk_widget_set_margin_top(warning, 12);
	gtk_box_append(GTK_BOX(holder), warning);
	gtk_box_append(GTK_BOX(holder), scroll);
	gtk_window_set_child(GTK_WINDOW(window), holder);
	gtk_window_present(GTK_WINDOW(window));
}
static void on_export_response(GtkNativeDialog *dialog, int response_id, gpointer user_data);

static GtkWidget *
create_app_icon_image(int pixel_size)
{
	if (g_file_test(ICONFILE, G_FILE_TEST_EXISTS)) {
		GtkWidget *image = gtk_image_new_from_file(ICONFILE);
		gtk_image_set_pixel_size(GTK_IMAGE(image), pixel_size);
		return image;
	}

	GtkWidget *image = gtk_image_new_from_icon_name("dialog-information-symbolic");
	gtk_image_set_pixel_size(GTK_IMAGE(image), pixel_size);
	return image;
}

static void
set_window_app_icon(GtkWindow *window)
{
	gtk_window_set_icon_name(window, "mport-manager");
}
static void create_update_tree(void);
static void populate_installed_packages(GtkTreeStore *);
static void populate_update_packages(GtkTreeStore *); 
static void populate_remote_index(GtkTreeStore *store);
static void search_remote_index(GtkTreeStore *store, const char *query);
static GtkWidget *create_header_bar(GtkWidget *window, GtkWidget *search);
static void create_detail_box(GtkWidget *parent);
static void create_stats_box(GtkWidget *parent);
static void available_row_click_handler(GtkTreeView *treeView, GtkTreePath *path, GtkTreeViewColumn *column, gpointer data);
static void clear_details(void);
static void installed_tree_available_row_click_handler(GtkTreeView *treeView, GtkTreePath *path, GtkTreeViewColumn *column, gpointer data);
static void available_cursor_changed_handler(GtkTreeView *treeView, gpointer data);
static void installed_cursor_changed_handler(GtkTreeView *treeView, gpointer data);
static void reset_progress_bar(void);
static void register_action_widget(GtkWidget *widget);
static gboolean begin_operation(void);
static void end_operation(void);
static gboolean quit_after_operation(gpointer user_data);
static gboolean on_window_close_request(GtkWindow *w, gpointer user_data);
static void lock_button_clicked(GtkButton *button, GtkWidget *parent);
static void unlock_button_clicked(GtkButton *button, GtkWidget *parent);
static mportPackageMeta** lookup_for_lock(mportInstance *mport, const char *packageName);
static gint run_dialog_sync(GtkDialog *dialog);

// mport stuff
static int delete(const char *);
static int install(mportInstance *, const char *);
static int install_depends(mportInstance *mport, const char *packageName, const char *version, mportAutomatic automatic, gchar **error);
static void set_install_error(gchar **error, const char *msg);
static mportIndexEntry ** lookupIndex(mportInstance *, const char *);
static int lock(mportInstance *mport, const char *packageName);
static int unlock(mportInstance *mport, const char *packageName);

/* Callbacks */
static void mport_gtk_msg_cb(const char *msg);
static int mport_gtk_confirm_cb(const char *msg, const char *yes, const char *no, int def);
static int mport_gtk_select_cb(const char *msg, mportIndexEntry **choices, int def);
static void mport_gtk_progress_init_cb(const char *title);
static void mport_gtk_progress_step_cb(int current, int total, const char *msg);
static void mport_gtk_progress_free_cb(void);

static void
activate(GtkApplication *app, gpointer user_data)
{
	GtkWidget *vbox, *authbox, *vauthbox;
	GtkWidget *submit; // search button
	GtkWidget *resetSearchButton;
	GtkWidget *scrolled_win;
	GtkWidget *stackSwitcher;
	GtkWidget *stack;

	// setup env for mport
	if (setenv("POSIXLY_CORRECT", "1", 1) == -1)
		err(EXIT_FAILURE, "setenv() failed");
	setlocale(LC_ALL, "");

	// hint to libmport to act differently depending on whether we're in a GUI or console context
	// used to avoid stopping services until triggers can be implemented.
	if (setenv("MPORT_GUI", "1", 1) == -1)
		err(EXIT_FAILURE, "setenv() failed");

	mport = mport_instance_new();
	if (mport == NULL) {
		errx(EXIT_FAILURE, "mport_instance_new() failed");
	}

	// init window
	window = gtk_application_window_new(app);
	gtk_window_set_title(GTK_WINDOW(window), NAME);
	gtk_widget_set_size_request(window, 800, 600);
	g_signal_connect(window, "close-request", G_CALLBACK(on_window_close_request), NULL);

	progressBar = gtk_progress_bar_new();
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progressBar), TRUE);

#if defined(DEBUG)
	g_print ("Initializing mport instance");
#endif

	if (mport_instance_init(mport, NULL, NULL, false, MPORT_VNORMAL) != MPORT_OK) {
		errx(1, "%s", mport_err_string());
	}
	mport->force = false;

	/* Setup callbacks */
	mport_set_msg_cb(mport, &mport_gtk_msg_cb);
	mport_set_confirm_cb(mport, &mport_gtk_confirm_cb);
	mport_set_select_cb(mport, &mport_gtk_select_cb);
	mport_set_progress_init_cb(mport, &mport_gtk_progress_init_cb);
	mport_set_progress_step_cb(mport, &mport_gtk_progress_step_cb);
	mport_set_progress_free_cb(mport, &mport_gtk_progress_free_cb);

	if (mport_index_load(mport) != MPORT_OK) {
		fprintf(stderr, "Unable to load package index; showing installed packages only: %s\n",
		        mport_err_string());
		show_installed_only();
		return;
	}

	// create search button
	submit = gtk_button_new_with_mnemonic("_Search");
	g_signal_connect(G_OBJECT(submit), "clicked",
	                 G_CALLBACK(button_clicked),
	                 (gpointer) window);

	// create reset search button
	resetSearchButton = gtk_button_new_with_mnemonic("_Reset");
	g_signal_connect(G_OBJECT(resetSearchButton), "clicked",
	                 G_CALLBACK(reset_search_button_clicked),
	                 (gpointer) window);

	register_action_widget(submit);
	register_action_widget(resetSearchButton);

	setup_tree();
	create_installed_tree();
	create_update_tree();

	stackSwitcher = gtk_stack_switcher_new();
	stack = gtk_stack_new();
	search = gtk_entry_new();

	authbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	gtk_box_append(GTK_BOX(authbox), search);
	gtk_box_append(GTK_BOX(authbox), submit);
	gtk_box_append(GTK_BOX(authbox), resetSearchButton);
	gtk_widget_set_hexpand(search, TRUE);

	vauthbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	gtk_box_append(GTK_BOX(vauthbox), authbox);

	/* Setup the final box for layout in the window */
	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	gtk_box_append(GTK_BOX(vbox), vauthbox);

	scrolled_win = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_win), tree);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled_win),
	                               GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);

	gtk_box_append(GTK_BOX(vbox), scrolled_win);
	gtk_widget_set_vexpand(scrolled_win, TRUE);
	create_detail_box(vbox);


	// Scroll for install packages
	GtkWidget *scrolled_installed = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_installed), installedTree);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled_installed),
	                               GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
	// create remove button on Installed Software
	GtkWidget *removeInstalledAppButton = gtk_button_new_with_mnemonic("_Remove Application");
	g_signal_connect(G_OBJECT(removeInstalledAppButton), "clicked",
	                 G_CALLBACK(installed_delete_button_clicked),
	                 (gpointer) window);
	// Create lock button
    GtkWidget *lockButton = gtk_button_new_with_mnemonic("_Lock");
    g_signal_connect(G_OBJECT(lockButton), "clicked",
                     G_CALLBACK(lock_button_clicked),
                     (gpointer) window);

    // Create unlock button
    GtkWidget *unlockButton = gtk_button_new_with_mnemonic("_Unlock");
    g_signal_connect(G_OBJECT(unlockButton), "clicked",
                     G_CALLBACK(unlock_button_clicked),
                     (gpointer) window);

	// Create audit button
	GtkWidget *auditButton = gtk_button_new_with_mnemonic("_Audit");
	g_signal_connect(G_OBJECT(auditButton), "clicked",
	                 G_CALLBACK(installed_audit_button_clicked),
	                 (gpointer) window);
	GtkWidget *updateSelectedButton = gtk_button_new_with_mnemonic("Update _Selected");
	g_signal_connect(G_OBJECT(updateSelectedButton), "clicked",
	                 G_CALLBACK(installed_update_button_clicked), (gpointer) window);
	GtkWidget *annotationsButton = gtk_button_new_with_mnemonic("_Annotations");
	g_signal_connect(G_OBJECT(annotationsButton), "clicked",
	                 G_CALLBACK(installed_annotations_button_clicked), (gpointer) window);

	// create installed box
	GtkWidget *installedBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	gtk_box_append(GTK_BOX(installedBox), scrolled_installed);
	gtk_widget_set_vexpand(scrolled_installed, TRUE);
	GtkWidget *buttonBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	gtk_box_append(GTK_BOX(buttonBox), removeInstalledAppButton);
    gtk_box_append(GTK_BOX(buttonBox), lockButton);
    gtk_box_append(GTK_BOX(buttonBox), unlockButton);
    gtk_box_append(GTK_BOX(buttonBox), auditButton);
	gtk_box_append(GTK_BOX(buttonBox), updateSelectedButton);
	gtk_box_append(GTK_BOX(buttonBox), annotationsButton);
	gtk_widget_set_hexpand(removeInstalledAppButton, TRUE);
	gtk_widget_set_hexpand(lockButton, TRUE);
	gtk_widget_set_hexpand(unlockButton, TRUE);
	gtk_widget_set_hexpand(auditButton, TRUE);
	register_action_widget(removeInstalledAppButton);
	register_action_widget(lockButton);
	register_action_widget(unlockButton);
	register_action_widget(auditButton);
	register_action_widget(updateSelectedButton);
	register_action_widget(annotationsButton);
	gtk_box_append(GTK_BOX(installedBox), buttonBox);


	// Scroll for updates
	GtkWidget *scrolled_updates = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_updates), updateTree);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled_updates),
	                               GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
	// create update button
	GtkWidget *updateButton = gtk_button_new_with_mnemonic("_Upgrade Installed Software");
	g_signal_connect(G_OBJECT(updateButton), "clicked",
	                 G_CALLBACK(update_button_clicked),
	                 (gpointer) window);
	// create update box
	GtkWidget *updateBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	gtk_box_append(GTK_BOX(updateBox), scrolled_updates);
	gtk_widget_set_vexpand(scrolled_updates, TRUE);
	gtk_box_append(GTK_BOX(updateBox), updateButton);
	register_action_widget(updateButton);
	// create stats box
	GtkWidget *statsBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	create_stats_box(statsBox);

	// create Maintenance box
	GtkWidget *maintenanceBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_margin_start(maintenanceBox, 15);
	gtk_widget_set_margin_end(maintenanceBox, 15);
	gtk_widget_set_margin_top(maintenanceBox, 15);
	gtk_widget_set_margin_bottom(maintenanceBox, 15);

	GtkWidget *maintenanceLabel = gtk_label_new("System Maintenance & Diagnostics");
	gtk_box_append(GTK_BOX(maintenanceBox), maintenanceLabel);

	GtkWidget *autoremoveBtn = gtk_button_new_with_label("Remove Orphan Dependencies (Autoremove)");
	g_signal_connect(G_OBJECT(autoremoveBtn), "clicked", G_CALLBACK(maintenance_autoremove_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), autoremoveBtn);

	GtkWidget *cleanBtn = gtk_button_new_with_label("Clean Package Cache");
	g_signal_connect(G_OBJECT(cleanBtn), "clicked", G_CALLBACK(maintenance_clean_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), cleanBtn);

	GtkWidget *verifyBtn = gtk_button_new_with_label("Verify Package Integrity");
	g_signal_connect(G_OBJECT(verifyBtn), "clicked", G_CALLBACK(maintenance_verify_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), verifyBtn);
	GtkWidget *verifyDepsBtn = gtk_button_new_with_label("Check Dependencies and Shared Libraries");
	g_signal_connect(G_OBJECT(verifyDepsBtn), "clicked", G_CALLBACK(maintenance_verify_dependencies_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), verifyDepsBtn);

	GtkWidget *mirrorBtn = gtk_button_new_with_label("Detect & Select Fastest Mirror");
	g_signal_connect(G_OBJECT(mirrorBtn), "clicked", G_CALLBACK(maintenance_mirror_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), mirrorBtn);
	GtkWidget *installFileBtn = gtk_button_new_with_label("Install Package File...");
	g_signal_connect(G_OBJECT(installFileBtn), "clicked", G_CALLBACK(maintenance_install_file_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), installFileBtn);

	GtkWidget *importBtn = gtk_button_new_with_label("Import Package List (Bulk Install)...");
	g_signal_connect(G_OBJECT(importBtn), "clicked", G_CALLBACK(maintenance_import_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), importBtn);

	GtkWidget *exportBtn = gtk_button_new_with_label("Export Installed Packages List...");
	g_signal_connect(G_OBJECT(exportBtn), "clicked", G_CALLBACK(maintenance_export_clicked), window);
	gtk_box_append(GTK_BOX(maintenanceBox), exportBtn);

	register_action_widget(autoremoveBtn);
	register_action_widget(cleanBtn);
	register_action_widget(verifyBtn);
	register_action_widget(verifyDepsBtn);
	register_action_widget(mirrorBtn);
	register_action_widget(installFileBtn);
	register_action_widget(importBtn);
	register_action_widget(exportBtn);


	// add all the stacks
	gtk_stack_add_titled(GTK_STACK(stack), vbox, "page-1", "Available Software");
	gtk_stack_add_titled(GTK_STACK(stack), installedBox, "page-2", "Installed Software");
	gtk_stack_add_titled(GTK_STACK(stack), updateBox, "page-3", "Updates");
	gtk_stack_add_titled(GTK_STACK(stack), statsBox, "page-4", "Stats");
	gtk_stack_add_titled(GTK_STACK(stack), maintenanceBox, "page-5", "Maintenance");

	gtk_stack_set_visible_child_name(GTK_STACK(stack), "page-1");

	gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(stackSwitcher), GTK_STACK(stack));

	GtkWidget *header_bar = create_header_bar(window, search);
	gtk_window_set_titlebar(GTK_WINDOW(window), header_bar);

	GtkWidget *stackHolder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	gtk_box_append(GTK_BOX(stackHolder), stackSwitcher);
	gtk_box_append(GTK_BOX(stackHolder), stack);
	gtk_widget_set_vexpand(stack, TRUE);
	gtk_box_append(GTK_BOX(stackHolder), progressBar);
	gtk_box_append(GTK_BOX(stackHolder), create_log_view());

	gtk_window_set_child(GTK_WINDOW(window), stackHolder);
	gtk_window_present(GTK_WINDOW(window));
}

int
main(int argc, char *argv[])
{
	GtkApplication *app;
	int status;

	app = gtk_application_new("org.midnightbsd.mport-manager", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	status = g_application_run(G_APPLICATION(app), argc, argv);
	g_object_unref(app);

	if (mport != NULL) {
		mport_instance_free(mport);
	}
	return status;
}

static void
mport_gtk_msg_cb(const char *msg)
{

	append_log_message(msg);
}

static int
mport_gtk_confirm_cb(const char *msg, const char *yes, const char *no, int def)
{
	bool response;

	response = msgbox_bool(GTK_WINDOW(window), msg, yes, no, def);
	if (response)
		return MPORT_OK;
	else
		return -1;
}

static int
mport_gtk_select_cb(const char *msg, mportIndexEntry **choices, int def)
{
	return msgbox_select(GTK_WINDOW(window), msg, choices, def);
}

static void
mport_gtk_progress_init_cb(const char *title)
{

	if (progressBar == NULL)
		return;
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progressBar), title);
	append_log_message(title);
}

static void
mport_gtk_progress_step_cb(int current, int total, const char *msg)
{
	gdouble percent;

	if (progressBar == NULL)
		return;

	if (total <= 0)
		return;

	if (current > total)
		current = total;

	percent = (gdouble) current / (gdouble) total;

	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progressBar), percent);

	while (g_main_context_pending(NULL)) {
		g_main_context_iteration(NULL, FALSE);
	}
}

static void
mport_gtk_progress_free_cb(void)
{
	if (progressBar == NULL)
		return;

	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progressBar), "Task Completed");
	append_log_message("Task Completed");
}

static void
reset_progress_bar(void)
{
	if (progressBar == NULL)
		return;

	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(progressBar), "");
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progressBar), 0.0);
}

/*
 * Remember an action widget so begin_operation()/end_operation() can toggle it.
 * The widgets live for the lifetime of the main window, which outlives every
 * operation, so no weak references are needed.
 */
static void
register_action_widget(GtkWidget *widget)
{

	if (widget == NULL)
		return;

	if (actionWidgets == NULL)
		actionWidgets = g_ptr_array_new();

	g_ptr_array_add(actionWidgets, widget);
}

static void
set_actions_sensitive(gboolean sensitive)
{

	if (actionWidgets == NULL)
		return;

	for (guint i = 0; i < actionWidgets->len; i++)
		gtk_widget_set_sensitive(GTK_WIDGET(g_ptr_array_index(actionWidgets, i)), sensitive);
}

/*
 * Claim the right to run an mport operation.  Returns FALSE when one is
 * already in flight, in which case the caller must return without touching
 * the mport instance.
 */
static gboolean
begin_operation(void)
{

	if (operationInProgress || quitRequested)
		return FALSE;

	operationInProgress = TRUE;
	set_actions_sensitive(FALSE);

	return TRUE;
}

static void
end_operation(void)
{

	operationInProgress = FALSE;
	set_actions_sensitive(TRUE);

	/* defer to an idle so the handler that ended the operation unwinds
	   before the window (and the widgets it may still touch) goes away. */
	static gboolean quitScheduled = FALSE;
	if (quitRequested && !quitScheduled) {
		quitScheduled = TRUE;
		g_idle_add(quit_after_operation, NULL);
	}
}

static gboolean
quit_after_operation(gpointer user_data)
{

	gtk_window_destroy(GTK_WINDOW(window));
	return G_SOURCE_REMOVE;
}

/*
 * Handles both the Quit button (via gtk_window_close) and the window
 * manager's close button.
 */
static gboolean
on_window_close_request(GtkWindow *w, gpointer user_data)
{

	if (!operationInProgress)
		return FALSE;

	if (!quitRequested) {
		quitRequested = TRUE;
		append_log_message("Quit requested; exiting after the current operation finishes.");
	}

	return TRUE;
}

static void
lock_button_clicked(GtkButton *button, GtkWidget *parent)
{
	g_print("Lock button clicked. Selected package: %s\n", selectedInstalled);

	if (!begin_operation())
		return;

    if (selectedInstalled[0] != '\0') {
        int result = lock(mport, selectedInstalled);
        if (result == MPORT_OK) {
            g_print("Successfully locked package: %s\n", selectedInstalled);
            msgbox(GTK_WINDOW(window), "Package locked successfully.");
			reload_installed();
        } else {
            g_print("Failed to lock package: %s\n", selectedInstalled);
            msgbox(GTK_WINDOW(window), "Failed to lock package.");
        }
    } else {
        msgbox(GTK_WINDOW(window), "Please select a package to lock.");
    }

	end_operation();
}

static void
unlock_button_clicked(GtkButton *button, GtkWidget *parent)
{
	g_print("Unlock button clicked. Selected package: %s\n", selectedInstalled);

	if (!begin_operation())
		return;

    if (selectedInstalled[0] != '\0') {
        int result = unlock(mport, selectedInstalled);
        if (result == MPORT_OK) {
            g_print("Successfully unlocked package: %s\n", selectedInstalled);
            msgbox(GTK_WINDOW(window), "Package unlocked successfully.");
			reload_installed();
        } else {
            g_print("Failed to unlock package: %s\n", selectedInstalled);
            msgbox(GTK_WINDOW(window), "Failed to unlock package.");
        }
    } else {
        msgbox(GTK_WINDOW(window), "Please select a package to unlock.");
    }

	end_operation();
}


static void
installed_tree_available_row_click_handler(GtkTreeView *treeView, GtkTreePath *path, GtkTreeViewColumn *column,
                                           gpointer data)
{
	GtkTreeIter iter;
	GtkTreeModel *model;

	reset_progress_bar();

	model = gtk_tree_view_get_model(treeView);

	if (gtk_tree_model_get_iter(model, &iter, path)) {
		gchar *name = NULL;
		gchar *version = NULL;

		gtk_tree_model_get(model, &iter, INST_TITLE_COLUMN, &name, -1);
		gtk_tree_model_get(model, &iter, INST_VERSION_COLUMN, &version, -1);

		if (name && version) {
			g_strlcpy(selectedInstalled, name, sizeof(selectedInstalled));
			g_strlcpy(selectedInstalledVersion, version, sizeof(selectedInstalledVersion));
		} else {
			selectedInstalled[0] = '\0';
			selectedInstalledVersion[0] = '\0';
		}

		g_free(name);
		g_free(version);
	}
}

static void
installed_cursor_changed_handler(GtkTreeView *treeView, gpointer data)
{
	GtkTreePath *path = NULL;
	GtkTreeViewColumn *column = NULL;

	/* the tree stores are rebuilt underneath us during an operation. */
	if (operationInProgress)
		return;

	gtk_tree_view_get_cursor(treeView, &path, &column);
	if (path == NULL)
		return;

	installed_tree_available_row_click_handler(treeView, path, column, data);
	gtk_tree_path_free(path);
}


static void
available_row_click_handler(GtkTreeView *treeView, GtkTreePath *path, GtkTreeViewColumn *column, gpointer data)
{
	GtkTreeIter iter;
	GtkTreeModel *model;
	mportIndexEntry **indexEntries = NULL;

	reset_progress_bar();

	model = gtk_tree_view_get_model(treeView);

	if (gtk_tree_model_get_iter(model, &iter, path)) {
		gchar *name;
		gchar *version;

		gtk_tree_model_get(model, &iter, TITLE_COLUMN, &name, -1);
		gtk_tree_model_get(model, &iter, VERSION_COLUMN, &version, -1);
		if (name == NULL || version == NULL) {
			g_free(name);
			g_free(version);
			return;
		}

		if (mport_index_lookup_pkgname(mport, name, &indexEntries) != MPORT_OK) {
			char *msg;
			if (asprintf(&msg, "Error looking up package name %s: %s\n", name, mport_err_string()) != -1) {
				(mport->msg_cb)(msg);
				free(msg);
			}
			/* the lookup allocates the vector before it can fail, so a
			   partially populated vector may still be attached. */
			mport_index_entry_free_vec(indexEntries);
			g_free(name);
			g_free(version);
			return;
		}

		gboolean found = FALSE;
		if (indexEntries != NULL) {
			mportIndexEntry **indexEntriesHead = indexEntries;
			while (*indexEntries != NULL) {
				if ((*indexEntries)->version != NULL && mport_version_cmp(version, (*indexEntries)->version) == 0) {

					gtk_label_set_text(GTK_LABEL(detail.label), (*indexEntries)->comment ? (*indexEntries)->comment : "");
					gtk_label_set_text(GTK_LABEL(detail.labelVersion), (*indexEntries)->version);
					gtk_label_set_text(GTK_LABEL(detail.labelName), (*indexEntries)->pkgname ? (*indexEntries)->pkgname : "");
					gtk_widget_set_tooltip_text(detail.labelName, (*indexEntries)->pkgname ? (*indexEntries)->pkgname : "");
					gtk_label_set_text(GTK_LABEL(detail.labelLicense), (*indexEntries)->license ? (*indexEntries)->license : "");
					gtk_label_set_text(GTK_LABEL(detail.labelType), (*indexEntries)->type == MPORT_TYPE_SYSTEM ? "System" : "Application");

					found = TRUE;
					break;
				}
				indexEntries++;
			}
			mport_index_entry_free_vec(indexEntriesHead);
		}

		/* don't leave the previous package's details on screen */
		if (!found)
			clear_details();

	#if defined(DEBUG)
			g_print ("The row containing the name '%s' has been double-clicked.\n", name);
	#endif

			g_free(name);
			g_free(version);
		}
	}

static void
available_cursor_changed_handler(GtkTreeView *treeView, gpointer data)
{
	GtkTreePath *path = NULL;
	GtkTreeViewColumn *column = NULL;

	/* this handler queries the index; don't re-enter libmport while an
	   operation is pumping the main loop from inside a callback. */
	if (operationInProgress)
		return;

	gtk_tree_view_get_cursor(treeView, &path, &column);
	if (path == NULL)
		return;

	available_row_click_handler(treeView, path, column, data);
	gtk_tree_path_free(path);
}

/**
 * @brief Creates and populates a box with package statistics.
 *
 * This function creates a vertical box containing labels for various package statistics,
 * including the number of installed packages, disk space occupied, and available packages.
 * The statistics are organized into sections for local and remote package databases.
 *
 * @param parent The parent widget to which the stats box will be added.
 *
 * @return This function does not return a value.
 */

static void
refresh_stats(void)
{
	char flatsize_str[32];
	char installed_str[16];
	char available_str[16];
	mportStats *s = NULL;
	if (mport_stats(mport, &s) != MPORT_OK)
	{
		const char* err_msg = mport_err_string();
        g_warning("Failed to get mport stats: %s", err_msg);
        msgbox(GTK_WINDOW(window), err_msg);  // Display error to user
      
		return;
	}

	if (s == NULL)
    {
        g_warning("mport_stats returned NULL");
        msgbox(GTK_WINDOW(window), "Failed to retrieve package statistics");
        return;
    }
	
	if (snprintf(installed_str, sizeof(installed_str), "%u", s->pkg_installed) < 0)
    {
        g_warning("Error formatting installed package count");
    }

    if (snprintf(available_str, sizeof(available_str), "%u", s->pkg_available) < 0)
    {
        g_warning("Error formatting available package count");
    }

	if (humanize_number(flatsize_str, sizeof(flatsize_str), s->pkg_installed_size, "B",
	 HN_AUTOSCALE, HN_DECIMAL | HN_IEC_PREFIXES) < 0)
    {
        g_warning("Error formatting installed size");
        snprintf(flatsize_str, sizeof(flatsize_str), "%lld B", (long long)s->pkg_installed_size);
    }
	gtk_label_set_text(GTK_LABEL(stats.labelInstalledPackages), installed_str);
	gtk_label_set_text(GTK_LABEL(stats.labelDiskSpaceOccupied), flatsize_str);
	gtk_label_set_text(GTK_LABEL(stats.labelPackagesAvailable), available_str);

	mport_stats_free(s);
}


static void
create_stats_box(GtkWidget *parent)
{
	// create labels
	stats.labelDiskSpaceOccupied = gtk_label_new("");
	stats.labelInstalledPackages = gtk_label_new("");
	stats.labelPackagesAvailable = gtk_label_new("");

	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);

	GtkWidget *localPackageDatabase = gtk_label_new("Local package database");
	gtk_widget_set_halign(localPackageDatabase, GTK_ALIGN_START);
	gtk_label_set_markup(GTK_LABEL(localPackageDatabase), "<b><span size=\"larger\">Local package database</span></b>");
	gtk_grid_attach(GTK_GRID(grid), localPackageDatabase, 0, 0, 2, 1);

	GtkWidget *installedPackagesLabel = gtk_label_new("Installed packages:");
	gtk_widget_set_halign(installedPackagesLabel, GTK_ALIGN_END);
	gtk_grid_attach(GTK_GRID(grid), installedPackagesLabel, 0, 1, 1, 1);
	gtk_widget_set_halign(stats.labelInstalledPackages, GTK_ALIGN_START);
	gtk_grid_attach(GTK_GRID(grid), stats.labelInstalledPackages, 1, 1, 1, 1);

	GtkWidget *diskSpaceLabel = gtk_label_new("Disk space used:");
	gtk_widget_set_halign(diskSpaceLabel, GTK_ALIGN_END);
	gtk_grid_attach(GTK_GRID(grid), diskSpaceLabel, 0, 2, 1, 1);
	gtk_widget_set_halign(stats.labelDiskSpaceOccupied, GTK_ALIGN_START);
	gtk_grid_attach(GTK_GRID(grid), stats.labelDiskSpaceOccupied, 1, 2, 1, 1);

	GtkWidget *remotePackageDatabase = gtk_label_new("Remote package database");
	gtk_widget_set_halign(remotePackageDatabase, GTK_ALIGN_START);
	gtk_label_set_markup(GTK_LABEL(remotePackageDatabase), "<b><span size=\"larger\">Remote package database</span></b>");
	gtk_grid_attach(GTK_GRID(grid), remotePackageDatabase, 0, 3, 2, 1);

	GtkWidget *paLabel = gtk_label_new("Packages available:");
	gtk_widget_set_halign(paLabel, GTK_ALIGN_END);
	gtk_grid_attach(GTK_GRID(grid), paLabel, 0, 4, 1, 1);
	gtk_widget_set_halign(stats.labelPackagesAvailable, GTK_ALIGN_START);
	gtk_grid_attach(GTK_GRID(grid), stats.labelPackagesAvailable, 1, 4, 1, 1);

	// Ensure all labels in the first column have the same width
	gtk_widget_set_size_request(installedPackagesLabel, 150, -1);
	gtk_widget_set_size_request(diskSpaceLabel, 150, -1);
	gtk_widget_set_size_request(paLabel, 150, -1);

	// Make the grid expand to fill available space
	gtk_widget_set_hexpand(grid, TRUE);
	gtk_widget_set_vexpand(grid, TRUE);

	// Add some padding around the grid
	GtkWidget *padding_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_margin_start(padding_box, 10);
	gtk_widget_set_margin_end(padding_box, 10);
	gtk_widget_set_margin_top(padding_box, 10);
	gtk_widget_set_margin_bottom(padding_box, 10);

	gtk_box_append(GTK_BOX(padding_box), grid);
	gtk_box_append(GTK_BOX(parent), padding_box);

	refresh_stats();
}

static void
create_detail_box(GtkWidget *parent)
{
	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	GtkWidget *iconBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	GtkWidget *rightBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
	GtkWidget *licenseBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	GtkWidget *typeBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);

	// buttons
	GtkWidget *buttonBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);

	// create install button and wire it up
	detail.installButton = gtk_button_new_with_mnemonic("_Install Application");
	g_signal_connect(G_OBJECT(detail.installButton), "clicked",
	                 G_CALLBACK(install_button_clicked),
	                 (gpointer) parent);
	gtk_box_append(GTK_BOX(buttonBox), detail.installButton);
	gtk_widget_set_hexpand(detail.installButton, TRUE);
	register_action_widget(detail.installButton);

	// set up placeholders for detail view
	detail.label = gtk_label_new("");
	detail.labelVersion = gtk_label_new("");
	detail.labelName = gtk_label_new("");
	detail.labelLicense = gtk_label_new("");
	detail.labelType = gtk_label_new("");
	detail.image = gtk_image_new_from_icon_name("dialog-information");
	gtk_image_set_pixel_size(GTK_IMAGE(detail.image), 48); 

	// setup  left label area
	gtk_box_set_homogeneous(GTK_BOX(iconBox), FALSE);
	gtk_box_append(GTK_BOX(iconBox), detail.image);
	gtk_box_append(GTK_BOX(iconBox), detail.labelName);
	gtk_box_append(GTK_BOX(iconBox), detail.labelVersion);

	
	// setup right side
	gtk_box_set_homogeneous(GTK_BOX(rightBox), FALSE);
	gtk_label_set_justify(GTK_LABEL(detail.label), GTK_JUSTIFY_LEFT);
	gtk_label_set_ellipsize(GTK_LABEL(detail.labelName), PANGO_ELLIPSIZE_END);
	gtk_label_set_xalign(GTK_LABEL(detail.label), 0.0);  // Left align the label
	gtk_box_append(GTK_BOX(rightBox), detail.label);

	// setup license
	gtk_box_set_homogeneous(GTK_BOX(licenseBox), FALSE);
	GtkWidget *licenseLabel = gtk_label_new("License: ");
	gtk_label_set_xalign(GTK_LABEL(licenseLabel), 0.0);  // Left align the label
	gtk_box_append(GTK_BOX(licenseBox), licenseLabel);
	gtk_label_set_xalign(GTK_LABEL(detail.labelLicense), 0.0);  // Left align the label
	gtk_box_append(GTK_BOX(licenseBox), detail.labelLicense);
	gtk_box_append(GTK_BOX(rightBox), licenseBox);

	// setup type
	gtk_box_set_homogeneous(GTK_BOX(typeBox), FALSE);
	GtkWidget *typeLabel = gtk_label_new("Type: ");
	gtk_label_set_xalign(GTK_LABEL(typeLabel), 0.0);  // Left align the label
	gtk_box_append(GTK_BOX(typeBox), typeLabel);
	gtk_label_set_xalign(GTK_LABEL(detail.labelType), 0.0);  // Left align the label
	gtk_box_append(GTK_BOX(typeBox), detail.labelType);
	gtk_box_append(GTK_BOX(rightBox), typeBox);


	// set up outer box
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 10);
	gtk_widget_set_margin_bottom(hbox, 10);

	gtk_box_append(GTK_BOX(hbox), iconBox);
	gtk_box_append(GTK_BOX(hbox), rightBox);
	gtk_widget_set_hexpand(iconBox, TRUE);
	gtk_widget_set_hexpand(rightBox, TRUE);

	// put our hbox for detail info into the vbox
	gtk_box_append(GTK_BOX(vbox), hbox);
	gtk_box_append(GTK_BOX(vbox), buttonBox);

	// add to the parent container.
	gtk_box_append(GTK_BOX(parent), vbox);
}

static GtkWidget *
create_header_bar(GtkWidget *window, GtkWidget *search)
{
	GtkWidget *header_bar = gtk_header_bar_new();
	GtkWidget *icon = create_app_icon_image(24);
	gtk_header_bar_pack_start(GTK_HEADER_BAR(header_bar), icon);

	GtkWidget *quit_btn = gtk_button_new_with_label("Quit");
	g_signal_connect_swapped(quit_btn, "clicked", G_CALLBACK(gtk_window_close), G_OBJECT(window));
	gtk_header_bar_pack_start(GTK_HEADER_BAR(header_bar), quit_btn);

	GtkWidget *edit_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_add_css_class(edit_box, "linked");

	GtkWidget *cut_btn = gtk_button_new_with_label("Cut");
	g_signal_connect(cut_btn, "clicked", G_CALLBACK(cut_clicked), G_OBJECT(search));
	gtk_box_append(GTK_BOX(edit_box), cut_btn);

	GtkWidget *copy_btn = gtk_button_new_with_label("Copy");
	g_signal_connect(copy_btn, "clicked", G_CALLBACK(copy_clicked), G_OBJECT(search));
	gtk_box_append(GTK_BOX(edit_box), copy_btn);

	GtkWidget *paste_btn = gtk_button_new_with_label("Paste");
	g_signal_connect(paste_btn, "clicked", G_CALLBACK(paste_clicked), G_OBJECT(search));
	gtk_box_append(GTK_BOX(edit_box), paste_btn);

	gtk_header_bar_pack_end(GTK_HEADER_BAR(header_bar), edit_box);

	return header_bar;
}

static void
update_button_clicked(GtkButton *button, GtkWindow *parent)
{
	if (!begin_operation())
		return;

	append_log_message("Starting upgrade...");

	int resultCode = mport_upgrade(mport);
	if (resultCode != MPORT_OK) {
		append_log_message(mport_err_string());
		msgbox(parent, mport_err_string());
	} else {
		append_log_message("Upgrade completed.");
	}

	refresh_stats();

	end_operation();
}


mportIndexEntry **
lookupIndex(mportInstance *mport, const char *packageName)
{
	mportIndexEntry **indexEntries = NULL;

	if (mport_index_lookup_pkgname(mport, packageName, &indexEntries) != MPORT_OK)
	{
		g_autofree gchar *message = g_strdup_printf(
			"Error looking up package name %s: %d %s\n",
			packageName, mport_err_code(), mport_err_string());
		msgbox_modal(GTK_WINDOW(window), "Error", "_Close", message);
		/* the lookup allocates the vector before it can fail, so a
		   partially populated vector may still be attached. */
		mport_index_entry_free_vec(indexEntries);
		return (NULL);
	}

	return (indexEntries);
}

static void
button_clicked(const GtkButton *button, const GtkWindow *parent)
{

	if (!begin_operation())
		return;

	do_search();

	end_operation();
}

static void
clear_details(void)
{
	gtk_label_set_text(GTK_LABEL(detail.label), "");
	gtk_label_set_text(GTK_LABEL(detail.labelVersion), "");
	gtk_label_set_text(GTK_LABEL(detail.labelName), "");
	gtk_widget_set_tooltip_text(detail.labelName, "");
	gtk_label_set_text(GTK_LABEL(detail.labelLicense), "");
	gtk_label_set_text(GTK_LABEL(detail.labelType), "");
}

static void
do_search(void)
{
	const gchar *query;

	query = gtk_editable_get_text(GTK_EDITABLE(search));
	if (query != NULL) {
		size_t len = strlen(query);
		if (len > 255) {
			msgbox(GTK_WINDOW(window), "Search query is too long. Maximum length is 255 characters.");
			return;
		}
		if (len > 0 && len < 2) {
			msgbox(GTK_WINDOW(window), "Search query is too short. Minimum length is 2 characters.");
			return;
		}
	}

	clear_details();

	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(tree));
	if (model != NULL) {
		gtk_tree_store_clear(GTK_TREE_STORE(model));
		search_remote_index(GTK_TREE_STORE(model), query);
	}
}

static void
reset_search_button_clicked(GtkButton *button, GtkWindow *parent)
{

	if (!begin_operation())
		return;

	gtk_editable_set_text(GTK_EDITABLE(search), "");
	do_search();

	end_operation();
}

static void
install_button_clicked(GtkButton *button, GtkWidget *parent)
{
	int resultCode = 0;

	if (!begin_operation())
		return;

	const gchar *c = gtk_label_get_text(GTK_LABEL(detail.labelName));
	if (c == NULL)
	{
		msgbox(GTK_WINDOW(window), "mport package name not defined.");
		end_operation();
		return;
	}
	resultCode = install(mport, c);
	g_print("Install returned %d\n", resultCode);

	/* reload search data after install */
	reload_installed();
	reload_updates();
	refresh_stats();
	do_search();

	end_operation();
}

static void
installed_delete_button_clicked(GtkButton *button, GtkWidget *parent)
{
	if (!begin_operation())
		return;

	if (selectedInstalled[0] != '\0') {
		int result = delete(selectedInstalled);
		g_print("Delete %s returned %d", selectedInstalled, result);

		/* reload search data after delete */
		reload_installed();
		reload_updates();
		refresh_stats();
		do_search();
	}

	end_operation();
}

static void
reload_updates(void) {
	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(updateTree));
	if (model != NULL) {
		gtk_tree_store_clear(GTK_TREE_STORE(model));
		populate_update_packages(GTK_TREE_STORE(model));
	}
}

static void
reload_installed(void) {
	g_print("Starting reload_installed\n");
	selectedInstalled[0] = '\0';
	selectedInstalledVersion[0] = '\0';
	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(installedTree));
	
	if (model == NULL) {
        g_critical("Failed to get tree model for installed packages");
        return;
    }

	GtkTreeStore *store = GTK_TREE_STORE(model);
    if (store == NULL) {
        g_critical("Tree model is not a GtkTreeStore");
        return;
    }

    gtk_tree_store_clear(store);
    g_print("Cleared installed packages tree\n");

    populate_installed_packages(store);
    g_print("Repopulated installed packages tree\n");

    g_print("Finished reload_installed\n");
}

static int
install(mportInstance *mport, const char *packageName)
{
	mportIndexEntry **indexEntry;
	mportIndexEntry **indexEntryHead;
	int resultCode = MPORT_OK;

	indexEntry = lookupIndex(mport, packageName);
	indexEntryHead = indexEntry;
	if (indexEntry == NULL || *indexEntry == NULL)
	{
		g_warning("Package %s not found in the index.", packageName);
		g_autofree gchar *message = g_strdup_printf(
			"Package %s not found in the index.",
			packageName);
		msgbox_modal(GTK_WINDOW(window), "Error", "_Close", message);
		if (indexEntryHead != NULL)
			mport_index_entry_free_vec(indexEntryHead);
		return MPORT_ERR_WARN;
	}

	if (indexEntry[1] != NULL)
	{
		GtkWidget *dialog;
		GtkWidget *content_area;
		GtkWidget *combo_box;
		gint result;
		int choice = 0;

		dialog = gtk_dialog_new_with_buttons("Select Package",
		                                     GTK_WINDOW(window),
		                                     GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
		                                     "_OK", GTK_RESPONSE_ACCEPT,
		                                     "_Cancel", GTK_RESPONSE_CANCEL,
		                                     NULL);
		set_window_app_icon(GTK_WINDOW(dialog));

		content_area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
		combo_box = gtk_combo_box_text_new();

		mportIndexEntry **i2 = indexEntry;
		int item = 0;
		while (*i2 != NULL)
		{
			char *package_info;
			if ((*i2)->pkgname == NULL || (*i2)->version == NULL) {
				gtk_window_destroy(GTK_WINDOW(dialog));
				mport_index_entry_free_vec(indexEntryHead);
				return MPORT_ERR_WARN;
			}
			if (asprintf(&package_info, "%s-%s", (*i2)->pkgname, (*i2)->version) == -1)
			{
				gtk_window_destroy(GTK_WINDOW(dialog));
				mport_index_entry_free_vec(indexEntryHead);
				return MPORT_ERR_WARN;
			}
			gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo_box), package_info);
			free(package_info);
			item++;
			i2++;
		}

		gtk_combo_box_set_active(GTK_COMBO_BOX(combo_box), 0);
		gtk_box_append(GTK_BOX(content_area), combo_box);

		result = run_dialog_sync(GTK_DIALOG(dialog));
		if (result == GTK_RESPONSE_ACCEPT)
		{
			choice = gtk_combo_box_get_active(GTK_COMBO_BOX(combo_box));
		}
		else
		{
			gtk_window_destroy(GTK_WINDOW(dialog));
			mport_index_entry_free_vec(indexEntryHead);
			return MPORT_ERR_WARN;
		}

		gtk_window_destroy(GTK_WINDOW(dialog));

		// gtk_combo_box_get_active() returns -1 when nothing is
		// selected; guard against an out-of-bounds pointer offset.
		if (choice < 0 || choice >= item)
		{
			mport_index_entry_free_vec(indexEntryHead);
			return MPORT_ERR_WARN;
		}

		// Set indexEntry to the chosen package
		indexEntry += choice;
	}

	// Perform the actual installation
	if ((*indexEntry)->pkgname == NULL || (*indexEntry)->version == NULL) {
		mport_index_entry_free_vec(indexEntryHead);
		return MPORT_ERR_WARN;
	}
	g_print("Starting installation of package: %s version: %s\n", (*indexEntry)->pkgname, (*indexEntry)->version);
 
	g_print("Calling install_depends...\n");
	g_autofree gchar *installError = NULL;
	resultCode = install_depends(mport, (*indexEntry)->pkgname, (*indexEntry)->version, MPORT_EXPLICIT, &installError);
	g_print("install_depends returned with code: %d\n", resultCode);

	if (resultCode != MPORT_OK && quitRequested)
	{
		g_autofree gchar *message = g_strdup_printf(
			"Installation of %s stopped for quit; dependencies already installed are kept.",
			packageName);
		append_log_message(message);
	}
	else if (resultCode != MPORT_OK)
	{
		const char *reason = installError != NULL ? installError : mport_err_string();
		g_warning("Failed to install package %s: %s", packageName, reason);

		g_autofree gchar *message = g_strdup_printf(
			"Failed to install package %s: %s",
			packageName, reason);
		msgbox_modal(GTK_WINDOW(window), "Error", "_Close", message);
	}
	else
	{
		g_print("Successfully installed package %s\n", packageName);
		g_autofree gchar *message = g_strdup_printf(
			"Successfully installed package %s",
			packageName);
		msgbox_modal(GTK_WINDOW(window), "Information", "_OK", message);
	}

	g_print("Freeing index entries...\n");
	mport_index_entry_free_vec(indexEntryHead);

	g_print("Finished installation process for package: %s\n", packageName);

	return (resultCode);
}

static int
install_depends(mportInstance *mport, const char *packageName, const char *version, mportAutomatic automatic, gchar **error)
{
	int result = mport_install(mport, packageName, version, NULL, automatic);
	if (result != MPORT_OK)
		set_install_error(error, mport_err_string());
	return result;
}

/*
 * Record the first failure of a dependency install so install() can report
 * it once, instead of every failing level popping its own dialog.
 */
static void
set_install_error(gchar **error, const char *msg)
{

	append_log_message(msg);
	if (error != NULL && *error == NULL)
		*error = g_strdup(msg != NULL ? msg : "unknown error");
}

#if 0 /* Dependency traversal belongs to libmport's mport_install(). */
static int
install_depends_limited(mportInstance *mport, const char *packageName, const char *version, mportAutomatic automatic, unsigned int depth, gchar **error)
{
	mportPackageMeta **packs = NULL;
	mportDependsEntry **depends = NULL;

        if (packageName == NULL || version == NULL)
                return (MPORT_ERR_FATAL);

        if (depth > MPORT_MANAGER_MAX_DEPENDENCY_DEPTH) {
                g_autofree gchar *message = g_strdup_printf(
                        "Dependency depth limit exceeded while installing %s-%s. "
                        "The dependency graph may contain a cycle.",
                        packageName, version);
                set_install_error(error, message);
                return (MPORT_ERR_FATAL);
        }

        if (mport_index_depends_list(mport, packageName, version, &depends) != MPORT_OK) {
                set_install_error(error, mport_err_string());
                /* the listing allocates the vector before it can fail, so a
                   partially populated vector may still be attached. */
                mport_index_depends_free_vec(depends);
                return mport_err_code();
        }

        if (mport_pkgmeta_search_master(mport, &packs, "pkg=%Q", packageName) != MPORT_OK) {
                set_install_error(error, mport_err_string());
                if (packs != NULL)
                        mport_pkgmeta_vec_free(packs);
                mport_index_depends_free_vec(depends);
                return mport_err_code();
        }

		gboolean installed = (packs != NULL && *packs != NULL);
		if (installed) {
				if ((*packs)->version == NULL || mport_version_cmp((*packs)->version, version) < 0) {
					installed = FALSE;
				}
        }

        if (!installed) {
                if (packs != NULL) {
                        mport_pkgmeta_vec_free(packs);
                        packs = NULL;
                }
                g_print("Installing dependencies...\n");
                /* Package is not installed. An empty dependency list is a
                   zero-length vector; NULL only if libmport's calloc failed. */
                mportDependsEntry **dependsHead = depends;
                while (depends != NULL && *depends != NULL) {
                        /* each install is complete before the next starts, so
                           stopping here leaves the package database consistent. */
                        if (quitRequested) {
                                mport_index_depends_free_vec(dependsHead);
                                return MPORT_ERR_WARN;
                        }
                        g_print("Installing dependency: %s version: %s\n", (*depends)->d_pkgname, (*depends)->d_version);

					int resultCode = install_depends_limited(mport, (*depends)->d_pkgname, (*depends)->d_version, MPORT_AUTOMATIC, depth + 1, error);
                        if (resultCode != MPORT_OK) {
                                mport_index_depends_free_vec(dependsHead);
                                return resultCode;
                        }
                        depends++;
                }
                if (quitRequested) {
                        mport_index_depends_free_vec(dependsHead);
                        return MPORT_ERR_WARN;
                }
                g_print("Installing main package...\n");
                if (mport_install(mport, packageName, version, NULL, automatic) != MPORT_OK) {
                        g_warning("Main package installation failed: %s", mport_err_string());
                        mport_index_depends_free_vec(dependsHead);
                        set_install_error(error, mport_err_string());
                        return mport_err_code();
                }
                mport_index_depends_free_vec(dependsHead);
        } else {
                /* already installed */
                g_print("Package already installed\n");
                mport_pkgmeta_vec_free(packs);
                if (depends != NULL) {
                        mport_index_depends_free_vec(depends);
                }
        }

		g_print("Exiting install_depends for package: %s\n", packageName);
        return (MPORT_OK);
}
#endif

static int
delete(const char *packageName)
{
    const char *where = "LOWER(pkg)=LOWER(%Q)";
	mportPackageMeta **packs = NULL;
	int result = MPORT_OK;

	if (packageName == NULL) {
		g_print("package name not defined\n");
		return MPORT_ERR_FATAL;
	}

    if (mport_pkgmeta_search_master(mport, &packs, where, packageName) != MPORT_OK) {
		g_print("package lookup failure %s: %s\n", packageName, mport_err_string());
        msgbox(GTK_WINDOW(window), mport_err_string());
        if (packs != NULL)
                mport_pkgmeta_vec_free(packs);
        return MPORT_ERR_FATAL;
    }

	if (packs == NULL || *packs == NULL) {
		g_autofree gchar *message = g_strdup_printf(
			"No packages installed matching '%s'",
			packageName);
		g_print("%s\n", message);
		msgbox_modal(GTK_WINDOW(window), "Error", "_Close", message);
		if (packs != NULL)
			mport_pkgmeta_vec_free(packs);
		return MPORT_ERR_WARN;
	}

	for (mportPackageMeta **pack = packs; *pack != NULL; pack++) {
		(*pack)->action = MPORT_ACTION_DELETE;
		if (mport_delete_primative(mport, *pack, 0) != MPORT_OK) {
			g_print("could not delete package %s: %s\n", packageName, mport_err_string());
            msgbox(GTK_WINDOW(window), mport_err_string());
			result = MPORT_ERR_FATAL;
			break;
        }
    }

    mport_pkgmeta_vec_free(packs);
    return result;
}

static GtkWidget *
create_log_view(void)
{
	GtkWidget *log_box;
	GtkWidget *log_label;
	GtkWidget *scrolled_log;

	logBuffer = gtk_text_buffer_new(NULL);
	logView = gtk_text_view_new_with_buffer(logBuffer);
	/* the view holds its own reference; logBuffer is borrowed from here on. */
	g_object_unref(logBuffer);
	gtk_text_view_set_editable(GTK_TEXT_VIEW(logView), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(logView), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(logView), TRUE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(logView), GTK_WRAP_WORD_CHAR);

	scrolled_log = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_log), logView);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled_log),
	                               GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_size_request(scrolled_log, -1, 140);

	log_label = gtk_label_new("Log");
	gtk_widget_set_halign(log_label, GTK_ALIGN_START);
	gtk_widget_set_margin_start(log_label, 5);

	log_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
	gtk_box_append(GTK_BOX(log_box), log_label);
	gtk_box_append(GTK_BOX(log_box), scrolled_log);

	return log_box;
}

static void
append_log_message(const char *msg)
{
	GtkTextIter end;
	GtkTextMark *end_mark;

	if (msg == NULL)
		return;

	if (logBuffer == NULL) {
		g_print("%s\n", msg);
		return;
	}

	gtk_text_buffer_get_end_iter(logBuffer, &end);
	gtk_text_buffer_insert(logBuffer, &end, msg, -1);
	if (msg[0] != '\0' && msg[strlen(msg) - 1] != '\n')
		gtk_text_buffer_insert(logBuffer, &end, "\n", -1);

	if (logView == NULL)
		return;

	gtk_text_buffer_get_end_iter(logBuffer, &end);
	end_mark = gtk_text_buffer_create_mark(logBuffer, NULL, &end, FALSE);
	gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(logView), end_mark);
	gtk_text_buffer_delete_mark(logBuffer, end_mark);
}


static void
on_msgbox_response(GtkDialog *dialog, gint response_id, gpointer user_data)
{
	gtk_window_destroy(GTK_WINDOW(dialog));
}

/**
 * Create a non-modal dialog with one OK button.
 */
static void
msgbox(GtkWindow *parent, const char *msg)
{
	GtkWidget *dialog, *label, *image, *hbox;

	dialog = gtk_dialog_new_with_buttons("Information",
										 parent, GTK_DIALOG_DESTROY_WITH_PARENT,
										 "_OK", GTK_RESPONSE_ACCEPT,
										 NULL);
	set_window_app_icon(GTK_WINDOW(dialog));

	label = gtk_label_new(msg ? msg : "");
	image = create_app_icon_image(48);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 10);
	gtk_widget_set_margin_bottom(hbox, 10);
	gtk_box_append(GTK_BOX(hbox), image);
	gtk_box_append(GTK_BOX(hbox), label);

	gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hbox);

	g_signal_connect(G_OBJECT(dialog), "response",
	                 G_CALLBACK(on_msgbox_response), NULL);
	gtk_window_present(GTK_WINDOW(dialog));
}

static void
msgbox_modal(GtkWindow *parent, const char *title, const char *button_label, const char *msg)
{
	GtkWidget *dialog, *label, *image, *hbox;

	dialog = gtk_dialog_new_with_buttons(title,
	                                     parent,
	                                     GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	                                     button_label, GTK_RESPONSE_ACCEPT,
	                                     NULL);
	set_window_app_icon(GTK_WINDOW(dialog));

	label = gtk_label_new(msg ? msg : "");
	image = create_app_icon_image(48);
	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_xalign(GTK_LABEL(label), 0.0f);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 10);
	gtk_widget_set_margin_bottom(hbox, 10);
	gtk_box_append(GTK_BOX(hbox), image);
	gtk_box_append(GTK_BOX(hbox), label);

	gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hbox);

	run_dialog_sync(GTK_DIALOG(dialog));
	gtk_window_destroy(GTK_WINDOW(dialog));
}

static void
on_dialog_response(GtkDialog *dialog, gint response_id, gpointer user_data)
{
    gint *response_ptr = user_data;
    *response_ptr = response_id;
    g_main_loop_quit((GMainLoop *)g_object_get_data(G_OBJECT(dialog), "loop"));
}

static gint
run_dialog_sync(GtkDialog *dialog)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    gint response = GTK_RESPONSE_NONE;

    g_object_set_data(G_OBJECT(dialog), "loop", loop);
    gulong handler = g_signal_connect(dialog, "response", G_CALLBACK(on_dialog_response), &response);

    gtk_window_present(GTK_WINDOW(dialog));
    g_main_loop_run(loop);

    /* the handler's user_data points at this stack frame and "loop" is
       about to be freed; detach both before returning. */
    g_signal_handler_disconnect(dialog, handler);
    g_object_set_data(G_OBJECT(dialog), "loop", NULL);
    g_main_loop_unref(loop);

    return response;
}

/**
 * Create a modal dialog with Yes/No question
 */
static bool
msgbox_bool(GtkWindow *parent, const char *msg, const char *yes, const char *no, int def)
{
	GtkWidget *dialog, *label, *image, *hbox;

	dialog = gtk_dialog_new_with_buttons("Question", parent,
	                                     GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
	                                     yes != NULL ? yes : "_Yes", GTK_RESPONSE_ACCEPT,
	                                     no != NULL ? no : "_No", GTK_RESPONSE_REJECT,
										 NULL);
	set_window_app_icon(GTK_WINDOW(dialog));
	if (def == 0)
		gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
	else if (def == 1)
		gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_REJECT);

	label = gtk_label_new(msg ? msg : "");
	image = create_app_icon_image(48);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 10);
	gtk_widget_set_margin_bottom(hbox, 10);
	gtk_box_append(GTK_BOX(hbox), image);
	gtk_box_append(GTK_BOX(hbox), label);

	gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), hbox);

	gint result = run_dialog_sync(GTK_DIALOG(dialog));
	gtk_window_destroy(GTK_WINDOW(dialog));
	return (result == GTK_RESPONSE_ACCEPT);
}

static int
msgbox_select(GtkWindow *parent, const char *msg, mportIndexEntry **choices, int def)
{
	GtkWidget *dialog, *label, *image, *hbox, *content, *combo;
	int count = 0;

	if (choices == NULL)
		return -1;

	while (choices[count] != NULL)
		count++;

	if (count == 0)
		return -1;

	dialog = gtk_dialog_new_with_buttons("Select Package", parent,
	    GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, NULL, NULL);
	gtk_dialog_add_button(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL);
	gtk_dialog_add_button(GTK_DIALOG(dialog), "_OK", GTK_RESPONSE_ACCEPT);
	set_window_app_icon(GTK_WINDOW(dialog));

	content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
	image = create_app_icon_image(48);
	label = gtk_label_new(msg ? msg : "");
	gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
	gtk_label_set_wrap(GTK_LABEL(label), TRUE);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
	gtk_widget_set_margin_start(hbox, 10);
	gtk_widget_set_margin_end(hbox, 10);
	gtk_widget_set_margin_top(hbox, 10);
	gtk_widget_set_margin_bottom(hbox, 10);
	gtk_box_append(GTK_BOX(hbox), image);
	gtk_box_append(GTK_BOX(hbox), label);
	gtk_box_append(GTK_BOX(content), hbox);

	combo = gtk_combo_box_text_new();
	for (int i = 0; i < count; i++) {
		char *item = NULL;
		if (asprintf(&item, "%s-%s - %s",
		    choices[i]->pkgname == NULL ? "" : choices[i]->pkgname,
		    choices[i]->version == NULL ? "" : choices[i]->version,
		    choices[i]->comment == NULL ? "" : choices[i]->comment) == -1) {
			item = NULL;
		}
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), item == NULL ? "" : item);
		free(item);
	}

	if (def >= 0 && def < count)
		gtk_combo_box_set_active(GTK_COMBO_BOX(combo), def);
	else
		gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);

	gtk_widget_set_margin_start(combo, 10);
	gtk_widget_set_margin_end(combo, 10);
	gtk_widget_set_margin_bottom(combo, 10);
	gtk_box_append(GTK_BOX(content), combo);

	gint result = run_dialog_sync(GTK_DIALOG(dialog));
	if (result == GTK_RESPONSE_ACCEPT) {
		int selected = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
		gtk_window_destroy(GTK_WINDOW(dialog));
		return selected;
	}

	gtk_window_destroy(GTK_WINDOW(dialog));
	return -1;
}


/* Copy the selected text to the clipboard and remove it from the buffer. */
static void
cut_clicked(GtkButton *cut, GtkEditable *textview)
{
	gtk_widget_activate_action(GTK_WIDGET(textview), "clipboard.cut", NULL);
}

/* Copy the selected text to the clipboard. */
static void
copy_clicked(GtkButton *copy, GtkEditable *textview)
{
	gtk_widget_activate_action(GTK_WIDGET(textview), "clipboard.copy", NULL);
}

/* Insert the text from the clipboard into the text buffer. */
static void
paste_clicked(GtkButton *paste, GtkEditable *textview)
{
	gtk_widget_activate_action(GTK_WIDGET(textview), "clipboard.paste", NULL);
}

static void
setup_tree(void) {
	GtkTreeStore *store;

	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

	store = gtk_tree_store_new(N_COLUMNS,
	                           G_TYPE_STRING,
	                           G_TYPE_STRING);

	populate_remote_index(store);

	tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	g_object_unref(G_OBJECT(store));
	gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(tree), false);

	renderer = gtk_cell_renderer_text_new();
	column = gtk_tree_view_column_new_with_attributes("Title",
	                                                  renderer,
	                                                  "text", TITLE_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(tree), column);

	renderer = gtk_cell_renderer_text_new();

	column = gtk_tree_view_column_new_with_attributes("Version", renderer,
	                                                  "text", VERSION_COLUMN,
	                                                  NULL);

	gtk_tree_view_append_column(GTK_TREE_VIEW(tree), column);

	g_signal_connect(G_OBJECT(tree), "cursor-changed",
	                 G_CALLBACK(available_cursor_changed_handler),
	                 (gpointer)NULL);
}

static void
create_installed_tree(void)
{
	GtkTreeStore *store;
	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

    store = gtk_tree_store_new(INST_N_COLUMNS,
		G_TYPE_STRING,  // INST_TITLE_COLUMN
		G_TYPE_STRING,  // INST_VERSION_COLUMN
		G_TYPE_STRING,  // INST_FLATSIZE_COLUMN
		G_TYPE_STRING); // INST_LOCK_STATUS_COLUMN

	populate_installed_packages(store);

	installedTree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	g_object_unref(G_OBJECT(store));
	gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(installedTree), false);

	renderer = gtk_cell_renderer_text_new();
	column = gtk_tree_view_column_new_with_attributes("Title",
	                                                  renderer,
	                                                  "text", INST_TITLE_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(installedTree), column);

	renderer = gtk_cell_renderer_text_new();

	column = gtk_tree_view_column_new_with_attributes("Version", renderer,
	                                                  "text", INST_VERSION_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(installedTree), column);

	renderer = gtk_cell_renderer_text_new();
    column = gtk_tree_view_column_new_with_attributes("Size", renderer,
                                                      "text", INST_FLATSIZE_COLUMN,
                                                      NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(installedTree), column);

	renderer = gtk_cell_renderer_text_new();
    column = gtk_tree_view_column_new_with_attributes("Lock Status", renderer,
                                                      "text", INST_LOCK_STATUS_COLUMN,
                                                      NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(installedTree), column);

	g_signal_connect(G_OBJECT(installedTree), "cursor-changed",
	                 G_CALLBACK(installed_cursor_changed_handler),
	                 (gpointer)NULL);
}

/*
 * Create the tree for the updates tab
 */
static void
create_update_tree(void)
{
	GtkTreeStore *store;

	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

	store = gtk_tree_store_new(UPD_N_COLUMNS,
	                           G_TYPE_STRING,
	                           G_TYPE_STRING,
	                           G_TYPE_STRING,
	                           G_TYPE_STRING);

	populate_update_packages(store);

	updateTree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	/* The view now holds a reference.  We can get rid of our own reference */
	g_object_unref(G_OBJECT(store));

	renderer = gtk_cell_renderer_text_new();
	column = gtk_tree_view_column_new_with_attributes("Title",
	                                                  renderer,
	                                                  "text", UPD_TITLE_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(updateTree), column);

	/* VERSION */
	renderer = gtk_cell_renderer_text_new();
	column = gtk_tree_view_column_new_with_attributes("Installed Version", renderer,
	                                                  "text", UPD_VERSION_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(updateTree), column);

	/* OS RELEASE */
	renderer = gtk_cell_renderer_text_new();
	column = gtk_tree_view_column_new_with_attributes("OS", renderer,
	                                                  "text", UPD_OS_RELEASE_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(updateTree), column);

	/* NEW VERSION */
	renderer = gtk_cell_renderer_text_new();
	// g_object_set (G_OBJECT (renderer), "foreground", "red", NULL);
	column = gtk_tree_view_column_new_with_attributes("New Version", renderer,
	                                                  "text", UPD_NEW_VERSION_COLUMN,
	                                                  NULL);
	gtk_tree_view_append_column(GTK_TREE_VIEW(updateTree), column);
}


static void
search_remote_index(GtkTreeStore *store, const char *query)
{
	mportIndexEntry **packs = NULL;
	mportIndexEntry **packsHead;

	if (query == NULL || query[0] == '\0') {
		populate_remote_index(store);
		return;
	}

	if (mport_index_search_term(mport, &packs, (char *)query) != MPORT_OK) {
		msgbox(GTK_WINDOW(window), mport_err_string());
		/* the search allocates the vector before it can fail, so a
		   partially populated vector may still be attached. */
		mport_index_entry_free_vec(packs);
		return;
	}
	if (packs == NULL)
		return;
	packsHead = packs;

	if (tree != NULL) {
		g_object_ref(store);
		gtk_tree_view_set_model(GTK_TREE_VIEW(tree), NULL);
	}

	while (*packs != NULL) {
		GtkTreeIter iter;
		gtk_tree_store_append(store, &iter, NULL);
		gtk_tree_store_set(store, &iter,
		                   TITLE_COLUMN, (*packs)->pkgname,
		                   VERSION_COLUMN, (*packs)->version,
		                   -1);
		packs++;
	}

	if (tree != NULL) {
		gtk_tree_view_set_model(GTK_TREE_VIEW(tree), GTK_TREE_MODEL(store));
		g_object_unref(store);
	}

	mport_index_entry_free_vec(packsHead);
}

static void
populate_remote_index(GtkTreeStore *store)
{
	mportIndexEntry **indexEntries = NULL;
	mportIndexEntry **indexEntriesHead;
	mportPackageMeta **packs = NULL;
	mportPackageMeta **packsHead;

	if (mport_index_list(mport, &indexEntries) != MPORT_OK) {
		msgbox(GTK_WINDOW(window), mport_err_string());
		/* the listing allocates the vector before it can fail, so a
		   partially populated vector may still be attached. */
		mport_index_entry_free_vec(indexEntries);
		return;
	}
	if (indexEntries == NULL)
		return;
	indexEntriesHead = indexEntries;

	if (mport_pkgmeta_list(mport, &packs) != MPORT_OK) {
		msgbox(GTK_WINDOW(window), mport_err_string());
		mport_index_entry_free_vec(indexEntriesHead);
		return;
	}
	packsHead = packs;

	/* Build a hash table of installed packages mapping package name to version string
	 * so the outer loop can do O(1) lookups without heap allocation churn. */
	GHashTable *installed_set = g_hash_table_new(g_str_hash, g_str_equal);
	if (packs != NULL) {
		while (*packs != NULL) {
			if ((*packs)->name != NULL && (*packs)->version != NULL) {
				g_hash_table_insert(installed_set, (gpointer)(*packs)->name, (gpointer)(*packs)->version);
			}
			packs++;
		}
	}

	/* Detach model from view during bulk insert to suppress per-row redraws. */
	if (tree != NULL) {
		g_object_ref(store);
		gtk_tree_view_set_model(GTK_TREE_VIEW(tree), NULL);
	}

	while (*indexEntries != NULL) {
		GtkTreeIter iter;
		const char *pkgname = (*indexEntries)->pkgname;
		const char *version = (*indexEntries)->version;
		gboolean installed = FALSE;

		if (pkgname != NULL && version != NULL) {
			const char *installed_ver = g_hash_table_lookup(installed_set, pkgname);
			if (installed_ver != NULL && strcmp(version, installed_ver) == 0) {
				installed = TRUE;
			}
		}

#ifdef DEBUG
		g_print("Working on %s\n", (*indexEntries)->pkgname);
#endif

		if (!installed && pkgname != NULL && version != NULL) {
			gtk_tree_store_append(store, &iter, NULL);
			gtk_tree_store_set(store, &iter,
			                   TITLE_COLUMN, pkgname,
			                   VERSION_COLUMN, version,
			                   -1);
		}

		indexEntries++;
	}

	if (tree != NULL) {
		gtk_tree_view_set_model(GTK_TREE_VIEW(tree), GTK_TREE_MODEL(store));
		g_object_unref(store);
	}

	g_hash_table_destroy(installed_set);
	mport_index_entry_free_vec(indexEntriesHead);
	if (packsHead != NULL)
		mport_pkgmeta_vec_free(packsHead);
}

static void
populate_installed_packages(GtkTreeStore *store)
{
	mportPackageMeta **packs = NULL;
	char flatsize_str[32];

    g_print("Starting populate_installed_packages\n");

	if (store == NULL) {
		g_critical("Store is NULL in populate_installed_packages");
		return;
	}

	if (mport_pkgmeta_list(mport, &packs) != MPORT_OK) {
		g_warning("Failed to get package list: %s", mport_err_string());
		msgbox(GTK_WINDOW(window), mport_err_string());
		return;
	}

	if (packs == NULL) {
        g_warning("No packages found");
        return;
    }

	if (installedTree != NULL) {
		g_object_ref(store);
		gtk_tree_view_set_model(GTK_TREE_VIEW(installedTree), NULL);
	}

	for (mportPackageMeta **pack = packs; pack && *pack; pack++) {
		GtkTreeIter iter;

        g_print("Processing package: %s\n", (*pack)->name ? (*pack)->name : "NULL");

		if ((*pack)->flatsize < 0) {
			g_warning("Invalid flatsize for package: %s", (*pack)->name);
            snprintf(flatsize_str, sizeof(flatsize_str), "Unknown");
        } else if (humanize_number(flatsize_str, sizeof(flatsize_str), (*pack)->flatsize, "B",
			HN_AUTOSCALE, HN_DECIMAL | HN_IEC_PREFIXES) < 0) {
			snprintf(flatsize_str, sizeof(flatsize_str), "%lld B", (long long)(*pack)->flatsize);
		}

		gtk_tree_store_append(store, &iter, NULL);

		const char *lock_status = (mport_lock_islocked(*pack) == MPORT_LOCKED) ? "Locked" : "Unlocked";

		g_print("Adding installed package: %s\n", (*pack)->name ? (*pack)->name : "NULL");


		gtk_tree_store_set(store, &iter,
		                   INST_TITLE_COLUMN, (*pack)->name ? (*pack)->name : "",
		                   INST_VERSION_COLUMN, (*pack)->version ? (*pack)->version : "",
						   INST_FLATSIZE_COLUMN, flatsize_str,
						   INST_LOCK_STATUS_COLUMN, lock_status,
		                   -1);
	}

	if (installedTree != NULL) {
		gtk_tree_view_set_model(GTK_TREE_VIEW(installedTree), GTK_TREE_MODEL(store));
		g_object_unref(store);
	}

	g_print("Finished populate_installed_packages\n");

	mport_pkgmeta_vec_free(packs);
}

static void
populate_update_packages(GtkTreeStore *store)
{
	mportPackageMeta **packs = NULL;

	g_debug("Starting populate_update_packages");

	if (mport_pkgmeta_list(mport, &packs) != MPORT_OK) {
		g_warning("Failed to get package list: %s", mport_err_string());
		msgbox(GTK_WINDOW(window), mport_err_string());
		return;
	}

	if (packs == NULL) {
		return;
	}

	char *os_release = mport_get_osrelease(mport);
	if (os_release == NULL) {
		g_warning("Failed to get OS release");
		msgbox(GTK_WINDOW(window), "Failed to get OS release");
		mport_pkgmeta_vec_free(packs);
		return;
	}

	mportIndexEntry **indexList = NULL;
	if (mport_index_list(mport, &indexList) != MPORT_OK) {
		g_warning("Failed to get remote index list: %s", mport_err_string());
		/* the listing allocates the vector before it can fail, so a
		   partially populated vector may still be attached. */
		mport_index_entry_free_vec(indexList);
		mport_pkgmeta_vec_free(packs);
		free(os_release);
		return;
	}

	GHashTable *index_cache = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
	for (mportIndexEntry **entry = indexList; entry && *entry; entry++) {
		if ((*entry)->pkgname != NULL) {
			GPtrArray *arr = g_hash_table_lookup(index_cache, (*entry)->pkgname);
			if (arr == NULL) {
				arr = g_ptr_array_new();
				g_hash_table_insert(index_cache, (gpointer)(*entry)->pkgname, arr);
			}
			g_ptr_array_add(arr, *entry);
		}
	}

	g_debug("OS Release: %s", os_release);

	if (updateTree != NULL) {
		g_object_ref(store);
		gtk_tree_view_set_model(GTK_TREE_VIEW(updateTree), NULL);
	}

	for (mportPackageMeta **pack = packs; pack && *pack; pack++) {
		if ((*pack)->name == NULL)
			continue;

		g_debug("Processing package: %s", (*pack)->name);

		GPtrArray *entries_arr = g_hash_table_lookup(index_cache, (*pack)->name);
		if (entries_arr == NULL || entries_arr->len == 0) {
			g_debug("No index entries for package: %s", (*pack)->name);
			continue;
		}

		for (guint i = 0; i < entries_arr->len; i++) {
			mportIndexEntry *entry = g_ptr_array_index(entries_arr, i);
			if (entry->version == NULL) {
				g_warning("Null version for package: %s", (*pack)->name);
				continue;
			}

			if ((*pack)->version == NULL) {
				g_warning("Null installed version for package: %s", (*pack)->name);
				continue;
			}

			int version_cmp = mport_version_cmp((*pack)->version, entry->version);
			int os_cmp = ((*pack)->os_release != NULL) ? mport_version_cmp((*pack)->os_release, os_release) : 0;

			g_debug("Package: %s, Installed: %s, Available: %s, OS: %s",
					(*pack)->name, (*pack)->version, entry->version, (*pack)->os_release ? (*pack)->os_release : "NULL");

			if (version_cmp < 0 || os_cmp < 0) {
				GtkTreeIter iter;
				gtk_tree_store_append(store, &iter, NULL);
				gtk_tree_store_set(store, &iter,
								   UPD_TITLE_COLUMN, (*pack)->name,
								   UPD_VERSION_COLUMN, (*pack)->version,
								   UPD_OS_RELEASE_COLUMN, (*pack)->os_release ? (*pack)->os_release : "",
								   UPD_NEW_VERSION_COLUMN, entry->version,
								   -1);

				g_debug("Added update for package: %s", (*pack)->name);
			}
		}
	}

	if (updateTree != NULL) {
		gtk_tree_view_set_model(GTK_TREE_VIEW(updateTree), GTK_TREE_MODEL(store));
		g_object_unref(store);
	}

	g_hash_table_destroy(index_cache);
	mport_index_entry_free_vec(indexList);

	g_debug("Finished populate_update_packages");

	free(os_release);
    mport_pkgmeta_vec_free(packs);
}

static mportPackageMeta** 
lookup_for_lock(mportInstance *mport, const char *packageName)
{
	mportPackageMeta **packs = NULL;

	if (packageName == NULL) {
		warnx("%s", "Specify package name");
		return (NULL);
	}

	if (mport_pkgmeta_search_master(mport, &packs, "pkg=%Q", packageName) != MPORT_OK) {
		warnx("%s", mport_err_string());
		if (packs != NULL)
			mport_pkgmeta_vec_free(packs);
		return (NULL);
	}

	if (packs == NULL) {
		warnx("Package name not found, %s", packageName);
	}

	return (packs);
}

static int
lock(mportInstance *mport, const char *packageName)
{
	mportPackageMeta **packs = lookup_for_lock(mport, packageName);

	if (packs == NULL)
		return (MPORT_ERR_FATAL);

	if (*packs == NULL) {
		mport_pkgmeta_vec_free(packs);
		return (MPORT_ERR_FATAL);
	}

	int ret = mport_lock_lock(mport, (*packs));
	mport_pkgmeta_vec_free(packs);
	return (ret);
}

static int
unlock(mportInstance *mport, const char *packageName)
{
	mportPackageMeta **packs = lookup_for_lock(mport, packageName);

	if (packs == NULL)
		return (MPORT_ERR_FATAL);

	if (*packs == NULL) {
		mport_pkgmeta_vec_free(packs);
		return (MPORT_ERR_FATAL);
	}

	int ret = mport_lock_unlock(mport, (*packs));
	mport_pkgmeta_vec_free(packs);
	return (ret);
}

static void
maintenance_autoremove_clicked(GtkButton *button, GtkWindow *parent)
{
	if (!begin_operation())
		return;

	append_log_message("Starting autoremove...");
	int resultCode = mport_autoremove(mport);
	if (resultCode != MPORT_OK) {
		append_log_message(mport_err_string());
		msgbox(parent, mport_err_string());
	} else {
		append_log_message("Autoremove completed.");
		msgbox(parent, "Autoremove completed successfully.");
	}
	reload_installed();
	reload_updates();
	refresh_stats();

	end_operation();
}

static void
maintenance_clean_clicked(GtkButton *button, GtkWindow *parent)
{
	int failures = 0;
	int result;

	if (!begin_operation())
		return;

	append_log_message("Starting cache cleanup...");

	result = mport_clean_database(mport);
	if (result != MPORT_OK) {
		failures++;
		g_autofree gchar *message = g_strdup_printf("Database cleanup failed: %s", mport_err_string());
		append_log_message(message);
	}

	result = mport_clean_oldpackages(mport);
	if (result != MPORT_OK) {
		failures++;
		g_autofree gchar *message = g_strdup_printf("Old package cleanup failed: %s", mport_err_string());
		append_log_message(message);
	}

	result = mport_clean_oldmtree(mport);
	if (result != MPORT_OK) {
		failures++;
		g_autofree gchar *message = g_strdup_printf("Old mtree cleanup failed: %s", mport_err_string());
		append_log_message(message);
	}

	result = mport_clean_tempfiles(mport);
	if (result != MPORT_OK) {
		failures++;
		g_autofree gchar *message = g_strdup_printf("Temporary file cleanup failed: %s", mport_err_string());
		append_log_message(message);
	}

	if (failures == 0) {
		append_log_message("Cache cleanup completed.");
		msgbox(parent, "Cache cleanup completed successfully.");
	} else {
		g_autofree gchar *message = g_strdup_printf(
			"Cache cleanup completed with %d failed operation%s. See the log for details.",
			failures, failures == 1 ? "" : "s");
		append_log_message(message);
		msgbox(parent, message);
	}
	refresh_stats();

	end_operation();
}

static void
maintenance_verify_clicked(GtkButton *button, GtkWindow *parent)
{
	mportPackageMeta **packs = NULL;

	if (!begin_operation())
		return;

	append_log_message("Starting packages verification...");
	if (mport_pkgmeta_list(mport, &packs) != MPORT_OK) {
		append_log_message("Failed to retrieve package list.");
		msgbox(parent, "Failed to retrieve package list.");
		end_operation();
		return;
	}

	if (packs == NULL || *packs == NULL) {
		append_log_message("No packages installed.");
		msgbox(parent, "No packages installed.");
		if (packs != NULL)
			mport_pkgmeta_vec_free(packs);
		end_operation();
		return;
	}

	int broken_count = 0;
	for (mportPackageMeta **pack = packs; *pack != NULL; pack++) {
		if (quitRequested) {
			append_log_message("Verification stopped for quit.");
			mport_pkgmeta_vec_free(packs);
			end_operation();
			return;
		}
		g_autofree gchar *log = g_strdup_printf("Verifying %s...", (*pack)->name);
		append_log_message(log);
		while (g_main_context_pending(NULL)) {
			g_main_context_iteration(NULL, FALSE);
		}
		if (mport_verify_package(mport, *pack) != MPORT_OK) {
			g_autofree gchar *err = g_strdup_printf("Package %s failed verification: %s", (*pack)->name, mport_err_string());
			append_log_message(err);
			broken_count++;
		}
	}

	mport_pkgmeta_vec_free(packs);

	g_autofree gchar *res = g_strdup_printf("Verification finished. Broken packages: %d", broken_count);
	append_log_message(res);
	if (broken_count > 0) {
		g_autofree gchar *msg = g_strdup_printf("Verification complete. %d packages failed verification. See logs for details.", broken_count);
		msgbox(parent, msg);
	} else {
		msgbox(parent, "Verification complete. All packages verified successfully.");
	}

	end_operation();
}

static void
maintenance_verify_dependencies_clicked(GtkButton *button, GtkWindow *parent)
{
	if (!begin_operation())
		return;
	int deps = mport_check_missing_depends(mport);
	int libs = mport_check_missing_shlibs(mport);
	if (deps < 0 || libs < 0) {
		append_log_message(mport_err_string());
		msgbox(parent, mport_err_string());
	} else {
		g_autofree gchar *message = g_strdup_printf("Missing dependencies: %d\nMissing shared libraries: %d", deps, libs);
		append_log_message(message);
		msgbox_modal(parent, "Dependency Verification", "_Close", message);
	}
	end_operation();
}

static void
maintenance_mirror_clicked(GtkButton *button, GtkWindow *parent)
{
	mportMirrorEntry **mirrorEntry = NULL;
	mportMirrorEntry **mirrorEntry_orig = NULL;
	char hostname[256];

	if (!begin_operation())
		return;

	append_log_message("Detecting fastest mirror...");
	if (mport_index_select_fastest_mirror(mport) != MPORT_OK) {
		append_log_message(mport_err_string());
		msgbox(parent, mport_err_string());
	} else {
		append_log_message("Fastest mirror selected.");
		msgbox(parent, "Fastest mirror selected.");
	}
	end_operation();
	return;

#if 0 /* Mirror selection belongs to libmport. */
	append_log_message("Detecting fastest mirror...");

	if (mport_index_mirror_list(mport, &mirrorEntry) != MPORT_OK) {
		append_log_message("Failed to fetch mirror list.");
		msgbox(parent, "Failed to fetch mirror list.");
		end_operation();
		return;
	}
	mirrorEntry_orig = mirrorEntry;

	long fastest = 99999;
	char country[sizeof(((mportMirrorEntry *)0)->country)] = "us";

	while (mirrorEntry != NULL && *mirrorEntry != NULL) {
		if (quitRequested)
			break;
		if ((*mirrorEntry)->url[0] == '\0') {
			mirrorEntry++;
			continue;
		}
		char *url_copy = g_strdup((*mirrorEntry)->url);
		if (url_copy == NULL) {
			append_log_message("Unable to allocate mirror URL buffer.");
			mirrorEntry++;
			continue;
		}
		char *p = strchr(url_copy, '/');
		if (p != NULL) {
			p++;
			if (*p == '/')
				p++;
		} else {
			p = url_copy;
		}
		char *end = strchr(p, '/');
		if (end != NULL) {
			*end = '\0';
		}
		strlcpy(hostname, p, sizeof(hostname));
		g_free(url_copy);

		g_autofree gchar *log = g_strdup_printf("Pinging mirror %s (%s)...", (*mirrorEntry)->country, hostname);
		append_log_message(log);
		while (g_main_context_pending(NULL)) {
			g_main_context_iteration(NULL, FALSE);
		}

		long rtt = ping(hostname);
		if (rtt != -1) {
			g_autofree gchar *rtt_log = g_strdup_printf("Mirror %s returned rtt %ld ms", (*mirrorEntry)->country, rtt);
			append_log_message(rtt_log);
			if (rtt < fastest) {
				fastest = rtt;
				strlcpy(country, (*mirrorEntry)->country, sizeof(country));
			}
		} else {
			append_log_message("Mirror timed out.");
		}

		mirrorEntry++;
	}

	if (mirrorEntry_orig != NULL) {
		mport_index_mirror_entry_free_vec(mirrorEntry_orig);
	}

	/* results are incomplete; don't save a mirror chosen from them. */
	if (quitRequested) {
		append_log_message("Mirror detection stopped for quit; setting not changed.");
		end_operation();
		return;
	}

	g_autofree gchar *log_res = g_strdup_printf("Mirror selection complete. Fastest: %s (%ld ms)", country, fastest);
	append_log_message(log_res);

	if (mport_setting_set(mport, "mirror_region", country) != MPORT_OK) {
		append_log_message("Failed to save mirror setting.");
		msgbox(parent, "Failed to save mirror setting.");
	} else {
		g_autofree gchar *msg = g_strdup_printf("Mirror set to region: %s", country);
		msgbox(parent, msg);
	}

	end_operation();
#endif
}

static void
on_install_file_response(GtkNativeDialog *dialog, int response_id, gpointer user_data)
{
	if (response_id == GTK_RESPONSE_ACCEPT) {
		GFile *file = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
		char *path = file == NULL ? NULL : g_file_get_path(file);
		if (file != NULL)
			g_object_unref(file);
		if (path == NULL) {
			msgbox(GTK_WINDOW(user_data), "No valid package file was selected.");
		} else if (mport_install_primative(mport, path, NULL, MPORT_EXPLICIT) != MPORT_OK) {
			append_log_message(mport_err_string());
			msgbox(GTK_WINDOW(user_data), mport_err_string());
		} else {
			append_log_message("Package file installed successfully.");
			reload_installed();
			reload_updates();
			refresh_stats();
		}
		g_free(path);
	}
	g_object_unref(dialog);
	end_operation();
}

static void
maintenance_install_file_clicked(GtkButton *button, GtkWindow *parent)
{
	if (!begin_operation())
		return;
	GtkFileChooserNative *native = gtk_file_chooser_native_new("Install Package File", parent,
	    GTK_FILE_CHOOSER_ACTION_OPEN, "_Install", "_Cancel");
	g_signal_connect(native, "response", G_CALLBACK(on_install_file_response), parent);
	gtk_native_dialog_show(GTK_NATIVE_DIALOG(native));
}

static void
on_import_response(GtkNativeDialog *dialog, int response_id, gpointer user_data)
{
	if (response_id == GTK_RESPONSE_ACCEPT) {
		GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
		GFile *file = gtk_file_chooser_get_file(chooser);
		char *filename = file == NULL ? NULL : g_file_get_path(file);
		if (file != NULL)
			g_object_unref(file);
		if (filename == NULL) {
			msgbox(GTK_WINDOW(user_data), "No valid package list file was selected.");
			g_object_unref(dialog);
			end_operation();
			return;
		}

		append_log_message("Importing packages...");
		int resultCode = mport_import(mport, filename);
		if (resultCode != MPORT_OK) {
			append_log_message(mport_err_string());
			msgbox(GTK_WINDOW(user_data), mport_err_string());
		} else {
			g_autofree gchar *log = g_strdup_printf("Imported successfully from %s", filename);
			append_log_message(log);
			msgbox(GTK_WINDOW(user_data), "Package list imported successfully.");
			reload_installed();
			reload_updates();
			refresh_stats();
		}
		g_free(filename);
	}
	g_object_unref(dialog);
	end_operation();
}

static void
maintenance_import_clicked(GtkButton *button, GtkWindow *parent)
{
	GtkFileChooserNative *native;
	GtkFileChooserAction action = GTK_FILE_CHOOSER_ACTION_OPEN;

	/* held until on_import_response() runs, so the chooser cannot be
	   opened twice or race another operation. */
	if (!begin_operation())
		return;

	native = gtk_file_chooser_native_new("Open Package List",
	                                     parent,
	                                     action,
	                                     "_Open",
	                                     "_Cancel");

	g_signal_connect(native, "response", G_CALLBACK(on_import_response), parent);
	gtk_native_dialog_show(GTK_NATIVE_DIALOG(native));
}

static void
on_export_response(GtkNativeDialog *dialog, int response_id, gpointer user_data)
{
	if (response_id == GTK_RESPONSE_ACCEPT) {
		GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
		GFile *file = gtk_file_chooser_get_file(chooser);
		char *filename = file == NULL ? NULL : g_file_get_path(file);
		if (file != NULL)
			g_object_unref(file);
		if (filename == NULL) {
			msgbox(GTK_WINDOW(user_data), "No valid package list path was selected.");
			g_object_unref(dialog);
			end_operation();
			return;
		}

		append_log_message("Exporting packages...");
		int resultCode = mport_export(mport, filename);
		if (resultCode != MPORT_OK) {
			append_log_message(mport_err_string());
			msgbox(GTK_WINDOW(user_data), mport_err_string());
		} else {
			g_autofree gchar *log = g_strdup_printf("Exported successfully to %s", filename);
			append_log_message(log);
			msgbox(GTK_WINDOW(user_data), "Package list exported successfully.");
		}
		g_free(filename);
	}
	g_object_unref(dialog);
	end_operation();
}

static void
maintenance_export_clicked(GtkButton *button, GtkWindow *parent)
{
	GtkFileChooserNative *native;
	GtkFileChooserAction action = GTK_FILE_CHOOSER_ACTION_SAVE;

	/* held until on_export_response() runs, so the chooser cannot be
	   opened twice or race another operation. */
	if (!begin_operation())
		return;

	native = gtk_file_chooser_native_new("Save Package List",
	                                     parent,
	                                     action,
	                                     "_Save",
	                                     "_Cancel");

	g_signal_connect(native, "response", G_CALLBACK(on_export_response), parent);
	gtk_native_dialog_show(GTK_NATIVE_DIALOG(native));
}

static void
installed_update_button_clicked(GtkButton *button, GtkWidget *parent)
{
	if (!begin_operation())
		return;
	if (selectedInstalled[0] == '\0') {
		msgbox(GTK_WINDOW(parent), "Select a package to update.");
	} else if (mport_update(mport, selectedInstalled) != MPORT_OK) {
		append_log_message(mport_err_string());
		msgbox(GTK_WINDOW(parent), mport_err_string());
	} else {
		append_log_message("Selected package updated.");
		reload_installed();
		reload_updates();
		refresh_stats();
	}
	end_operation();
}

static void
installed_annotations_button_clicked(GtkButton *button, GtkWidget *parent)
{
	char **tags = NULL;
	int count = 0;
	GString *text;
	if (!begin_operation())
		return;
	if (selectedInstalled[0] == '\0') {
		msgbox(GTK_WINDOW(parent), "Select a package to view annotations.");
		end_operation();
		return;
	}
	if (mport_annotation_list(mport, selectedInstalled, &tags, &count) != MPORT_OK) {
		msgbox(GTK_WINDOW(parent), mport_err_string());
		end_operation();
		return;
	}
	text = g_string_new(count == 0 ? "No annotations." : "");
	for (int i = 0; i < count; i++) {
		char *value = NULL;
		if (mport_annotation_get(mport, selectedInstalled, tags[i], &value) == MPORT_OK)
			g_string_append_printf(text, "%s: %s\n", tags[i], value == NULL ? "" : value);
		free(value);
		free(tags[i]);
	}
	free(tags);
	msgbox_modal(GTK_WINDOW(parent), "Package Annotations", "_Close", text->str);
	g_string_free(text, TRUE);
	end_operation();
}

static void
installed_audit_button_clicked(GtkButton *button, GtkWidget *parent)
{
	if (!begin_operation())
		return;

	if (selectedInstalled[0] == '\0') {
		msgbox(GTK_WINDOW(parent), "No package selected.");
		end_operation();
		return;
	}

	g_autofree gchar *log = g_strdup_printf("Auditing package %s...", selectedInstalled);
	append_log_message(log);

	char *output = mport_audit(mport, selectedInstalled, false);
	if (output == NULL || *output == '\0') {
		g_autofree gchar *res_log = g_strdup_printf("No known vulnerabilities for %s.", selectedInstalled);
		append_log_message(res_log);
		msgbox(GTK_WINDOW(parent), "No known vulnerabilities found.");
		free(output);
	} else {
		append_log_message(output);
		msgbox_modal(GTK_WINDOW(parent), "Vulnerability Audit Report", "_Close", output);
		free(output);
	}

	end_operation();
}
