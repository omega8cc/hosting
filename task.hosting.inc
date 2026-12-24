<?php

/**
 * @file
 * Drush include for the Hosting module's hosting task command.
 */

/**
 * Log a message to the current task's node if possible, the screen otherwise.
 */
function _hosting_task_log($entry) {
  $task = drush_get_context('HOSTING_TASK');
  if ($task->vid) {
    hosting_task_log($task->vid, $entry['type'], $entry['message'], isset($entry['error']) ? $entry['error'] : '', $entry['timestamp']);
  }
  else {
    _hosting_task_log_print($entry);
  }
  if (drush_get_option('debug', FALSE)) {
    _hosting_task_log_print($entry);
  }
}

/**
 * Switch between Drush 8's OO logging and the older private function.
 */
function _hosting_task_log_print($entry) {
  if (function_exists('_drush_print_log')) {
    // Remove after dropping Drush 6 comaptibility.
    return _drush_print_log($entry);
  }
  else {
    $logger = new Drush\Log\Logger();
    return $logger->log($entry['type'], $entry['message'], $entry);
  }
}

/**
 * Validate hook for the hosting-task Drush command.
 *
 * We do some magic in this command to allow the user to run either a specific
 * task by specifying a node id or chosen task type by specifying the type of
 * task, e.g. 'verify' or 'migrate'.
 *
 * @see drush_hosting_task()
 */
function drush_hosting_task_validate($id, $type = NULL) {
  drush_set_option('user', 1);
  drush_bootstrap(DRUSH_BOOTSTRAP_DRUPAL_LOGIN);

  // Initialize the task object.
  $task = NULL;

  // Load the task by ID if it's numeric.
  if (is_numeric($id)) {
    $task = node_load($id);
    $is_numeric = $id;
  }
  // Create a new task based on context ID and task type.
  elseif (is_string($id) && isset($type)) {
    $is_string = $id . ' : ' . $type;
    $ref = hosting_context_load($id);
    if ($ref->nid) {
      $ref_nid = $ref->nid;
      // Get additional arguments to the drush command and convert them to "task_args" as expected by the task node.
      $task_args = array();
      // Parse task_arguments passed to drush in the format "name=value".
      // phpcs:ignore PHPCompatibility.FunctionUse.ArgumentFunctionsReportCurrentValue.NeedsInspection
      $arguments = func_get_args();
      $drush_args = array_splice($arguments, 2);
      foreach ($drush_args as $i => $arg) {
        // Only the first "=" ends the name: the value may hold more of them.
        list($name, $value) = array_pad(explode('=', $arg, 2), 2, '');
        $task_args[$name] = $value;
      }
      $task = hosting_add_task($ref->nid, $type, $task_args);
    }
  }

  // Ensure the task object is loaded before proceeding.
  if ($task) {
    // Further validation and processing of the task.
    if ($task->type == 'task') {
      $task->ref = node_load($task->rid);
      $task->options = array();
      $task->context_options = array(
        'context_type' => $task->ref->type,
        'master_url' => url('', array('absolute' => TRUE)),
        'root' => NULL,
        'uri' => NULL,
      );
      $task->args = array();
      $task->changed = REQUEST_TIME;
      $task->executed = REQUEST_TIME;
      /* if not already running, remove the task from the queue
       * this is to avoid concurrent task runs */
      if ($task->task_status == HOSTING_TASK_PROCESSING && !drush_get_option('force', FALSE)) {
        return drush_set_error('HOSTING_TASK_RUNNING', dt("This task is already running, use --force"));
      }
      if ($task->task_status != HOSTING_TASK_QUEUED && !drush_get_option('force', FALSE)) {
        return drush_set_error('HOSTING_TASK_NOT_QUEUED', dt("This task is not queued, use --force"));
      }

      // One runner per instance, before this task's row is touched (the
      // string form above has already created its node; the backup mode
      // control file below is shared, one-shot state): wait for the
      // instance's runner lock, then leave THIS task alone when a live
      // runner still holds it. Nothing of this task is saved on that path,
      // so the shutdown handler has no task to mark and a queued row stays
      // QUEUED for the next dispatch or sweep. --force does not bypass this:
      // the forced callers were the ones starting beside a running task. The
      // lock is held by this process's connection until exit, after the
      // final status write. A holder past the ceiling no longer counts,
      // before and after the wait: this task then runs beside it, loudly.
      $runner_wait = max(0, (int) drush_get_option('runner-wait', HOSTING_TASK_RUNNER_WAIT));
      $loaded_status = $task->task_status;
      $got = 'unknown';
      if (function_exists('hosting_task_runner_lock_acquire')) {
        // A task run from inside a running task's backend (provision's
        // clone, import and migrate verify their sites and platforms that
        // way) is the holder's own, synchronous work: it runs under the
        // holder's lock, it never waits on its own ancestor.
        $parent = hosting_task_runner_lock_holder_record();
        $stale = FALSE;
        if ($parent && hosting_task_runner_is_ancestor($parent['pid'])) {
          drush_log(dt("Task @nid runs inside the runner of task @parent (pid @pid), under its lock.", array('@nid' => $task->nid, '@parent' => $parent['nid'], '@pid' => $parent['pid'])), 'notice');
          $got = 'nested';
        }
        else {
          $stale = hosting_task_runner_lock_stale();
        }
        if ($got === 'nested') {
          // nothing to take
        }
        elseif ($stale) {
          hosting_task_runner_lock_stale_notice($stale, dt('Task node/@nid', array('@nid' => $task->nid)));
          $got = 'stale';
        }
        else {
          $got = hosting_task_runner_lock_acquire($runner_wait, $task->nid);
          if ($got === FALSE) {
            $stale = hosting_task_runner_lock_stale();
            if ($stale) {
              hosting_task_runner_lock_stale_notice($stale, dt('Task node/@nid', array('@nid' => $task->nid)));
              $got = 'stale';
            }
          }
        }
      }
      if ($got === 'unknown') {
        watchdog('hosting_task', 'The task runner lock gave no verdict on this server; task node/@nid runs without it.', array('@nid' => $task->nid), WATCHDOG_WARNING);
        drush_log(dt("The task runner lock gave no verdict on this server; running task @nid without it.", array('@nid' => $task->nid)), 'warning');
      }
      elseif ($got === FALSE) {
        $holder = hosting_task_runner_lock_holder();
        $running = hosting_task_running_now();
        $args = array(
          '@nid' => $task->nid,
          '@holder' => $holder ? dt('server connection @conn', array('@conn' => $holder)) : dt('a runner that released it just now'),
          '@task' => $running ? dt(', likely task node/@other pid @pid', array('@other' => $running->nid, '@pid' => $running->pid)) : '',
          '@wait' => $runner_wait,
        );
        if ($loaded_status == HOSTING_TASK_QUEUED) {
          watchdog('hosting_task', 'Task node/@nid left queued: another task\'s runner holds this instance (@holder@task) after @wait seconds; one task runs at a time, the next pass runs this one.', $args, WATCHDOG_WARNING);
          if (function_exists('hosting_task_note_waiting')) {
            hosting_task_note_waiting($task, t('Not started yet: another task runner held this instance (@holder@task) for @wait seconds, and one task runs at a time; the next pass starts this one.', $args));
          }
          return drush_set_error('HOSTING_TASK_RUNNER_BUSY', dt("Task @nid left queued: another task's runner holds this instance (@holder@task) after @wait seconds; one task runs at a time, the next pass runs this one.", $args));
        }
        watchdog('hosting_task', 'Task node/@nid not run: another task\'s runner holds this instance (@holder@task) after @wait seconds; one task runs at a time, re-issue the forced run once it is free.', $args, WATCHDOG_WARNING);
        return drush_set_error('HOSTING_TASK_RUNNER_BUSY', dt("Task @nid not run: another task's runner holds this instance (@holder@task) after @wait seconds; one task runs at a time, re-issue the forced run once it is free.", $args));
      }
      // A queued task another runner completed while this one waited (two
      // runners loaded it QUEUED in the same instant) must not run twice:
      // the lock made them take turns, the second sees the change here. A
      // forced run of a task loaded in any other status proceeds: the lock
      // proves no live runner holds the instance, whatever the row says.
      $fresh = node_load($task->nid, NULL, TRUE);
      if (!$fresh) {
        watchdog('hosting_task', 'Task node/@nid vanished while this runner waited for the instance; not running it.', array('@nid' => $task->nid), WATCHDOG_NOTICE);
        return drush_set_error('HOSTING_TASK_GONE', dt("Task @nid vanished while this runner waited for the instance; not running it.", array('@nid' => $task->nid)));
      }
      if ($loaded_status == HOSTING_TASK_QUEUED && $fresh->task_status != HOSTING_TASK_QUEUED) {
        $args = array('@nid' => $task->nid, '@status' => _hosting_parse_error_code($fresh->task_status));
        watchdog('hosting_task', 'Task node/@nid: its status changed while this runner waited for the instance (now @status); not running it.', $args, WATCHDOG_NOTICE);
        return drush_set_error('HOSTING_TASK_TAKEN', dt("Task @nid: its status changed while this runner waited for the instance (now @status); not running it.", $args));
      }
      // The task's object (the site or platform) was loaded before the wait
      // and may have changed under the task that held the lock -- a Migrate
      // moves a site's platform, a Rename its uri -- and the context this
      // task saves must be the current one, not the pre-wait snapshot.
      $ref = node_load($task->rid, NULL, TRUE);
      if (!is_object($ref)) {
        watchdog('hosting_task', 'The object of task node/@nid (node/@rid) vanished while this runner waited for the instance; not running it.', array('@nid' => $task->nid, '@rid' => $task->rid), WATCHDOG_NOTICE);
        return drush_set_error('HOSTING_TASK_GONE', dt("The object of task @nid (node @rid) vanished while this runner waited for the instance; not running it.", array('@nid' => $task->nid, '@rid' => $task->rid)));
      }
      $task->ref = $ref;
      $task->context_options['context_type'] = $ref->type;
      // The task starts now, not when drush bootstrapped before the wait
      // (node_save() stamps `changed` itself; `executed` feeds the duration
      // and the reaper's grace).
      $task->executed = time();

      // A site or platform recorded as deleted has no context left (its
      // delete task removed it): a task other than the delete itself is not
      // run. Run against @none, as before, it re-created the deleted node's
      // alias and verified a phantom server context named "none", then
      // reported success. Refused here, before the command hook, so no
      // module rollback hook runs (an install's or import's would set the
      // deleted site back to disabled); marked failed first, so the queue
      // does not re-select a task left queued.
      if ((($ref->type == 'site' && isset($ref->site_status) && $ref->site_status == HOSTING_SITE_DELETED)
        || ($ref->type == 'platform' && isset($ref->platform_status) && $ref->platform_status == HOSTING_PLATFORM_DELETED))
        && $task->task_type != 'delete') {
        $task->task_status = HOSTING_TASK_ERROR;
        $task->revision = TRUE;
        node_save($task);
        // The task log callback is not installed yet and a forked runner's
        // output is thrown away: write the reason on the failed revision.
        $reason = dt('@title (node @nid) is deleted: the @type task is not run.', array('@title' => $ref->title, '@nid' => $ref->nid, '@type' => $task->task_type));
        hosting_task_log($task->vid, 'error', $reason);
        return drush_set_error('HOSTING_TASK_TARGET_DELETED', $reason);
      }

      // Now you can safely access task arguments.
      // A backup task created without an explicit mode (CLI hosting-task,
      // API hosting_add_task, queued nightly backups) must produce the same
      // self-contained archive the panel's default produces. Without this
      // default the backend falls to the legacy modeless path, which on
      // mydumper-enabled systems dumps only to the transient tmp_expim store
      // and packs files/private as bare symlinks - an archive that cannot
      // restore its own database. Internal safety copies (clone, migrate,
      // restore) are not created through this runner; their fast path is
      // untouched.
      if ($task->task_type == 'backup' && empty($task->task_args['backup_mode'])) {
        // A Grav site on the 'none' server gets the truthful files-only mode:
        // the mysqldump-carrying default would register a lying label there
        // (no dump exists to add), and the grav backend refuses
        // backup_mysqldump_only outright. A Grav site with a database takes
        // the restorable default below like every other site. Inert while
        // hosting_grav is off.
        if (function_exists('hosting_grav_platform_is_grav') && isset($task->ref->platform)
          && hosting_grav_platform_is_grav($task->ref->platform)
          && (empty($task->ref->db_server) || hosting_grav_db_server_is_none($task->ref->db_server))) {
          $task->task_args['backup_mode'] = 'site_files_without_db_backup';
          drush_log(dt("No backup_mode in the task arguments - defaulting to the Grav files-only mode: site_files_without_db_backup"), 'queue');
        }
        // A static copy has no database in any case.
        elseif (function_exists('hosting_static_site_is_static') && hosting_static_site_is_static($task->ref)) {
          $task->task_args['backup_mode'] = 'site_files_without_db_backup';
          drush_log(dt("No backup_mode in the task arguments - defaulting to the files-only mode of a static copy: site_files_without_db_backup"), 'queue');
        }
        else {
          $task->task_args['backup_mode'] = 'site_files_with_mysqldump';
          drush_log(dt("No backup_mode in the task arguments - defaulting to the restorable mode: site_files_with_mysqldump"), 'queue');
        }
      }
      if (!empty($task->task_args['backup_mode'])) {
        $selected_backup_mode = $task->task_args['backup_mode'];
        $bytes_written = file_put_contents(AEGIR_BACKUP_MODE_CTRL, $selected_backup_mode, LOCK_EX);
        if ($bytes_written === FALSE && is_file(AEGIR_BACKUP_MODE_CTRL)) {
          // A leftover file with bad perms can defeat the rewrite; replace it.
          @unlink(AEGIR_BACKUP_MODE_CTRL);
          $bytes_written = file_put_contents(AEGIR_BACKUP_MODE_CTRL, $selected_backup_mode, LOCK_EX);
        }
        if ($bytes_written === FALSE) {
          // The ctrl file is the only transport of the selected mode to the
          // backend; continuing would run the backup with a stale or foreign
          // mode instead of the one selected in the form. Fail closed - but
          // mark the task failed FIRST: erroring out of validate while the
          // node is still QUEUED would make the queue re-select it forever.
          $task->task_status = HOSTING_TASK_ERROR;
          $task->revision = TRUE;
          node_save($task);
          return drush_set_error('HOSTING_TASK_BACKUP_MODE', dt("Could not write the backup mode control file @path - aborting instead of running the backup with a stale mode.", array('@path' => AEGIR_BACKUP_MODE_CTRL)));
        }
      }
      elseif (is_file(AEGIR_BACKUP_MODE_CTRL)) {
        // No mode selected for this task: a leftover mode from an earlier
        // backup task must never leak into this task's implicit backups
        // (restore/delete safety copies and queued nightly backups would
        // silently inherit it - e.g. a stale DB-only mode strips all site
        // files from them). Only a genuinely stale file is removed: a young
        // one may be a concurrent parallel worker's live mode, written
        // seconds ago and not yet consumed by its backend.
        $ctrl_mtime = filemtime(AEGIR_BACKUP_MODE_CTRL);
        if ($ctrl_mtime !== FALSE && (REQUEST_TIME - $ctrl_mtime) > 900) {
          @unlink(AEGIR_BACKUP_MODE_CTRL);
          if (is_file(AEGIR_BACKUP_MODE_CTRL)) {
            drush_log(dt("Could not remove the stale backup mode control file @path - implicit backups may inherit its mode.", array('@path' => AEGIR_BACKUP_MODE_CTRL)), 'warning');
          }
        }
      }

      $task->task_status = HOSTING_TASK_PROCESSING;
      $task->revision = TRUE;

      // Save the task node after setting its status.
      node_save($task);

      // Record this runner's PID on the fresh PROCESSING revision. The final
      // status is written only in this process's shutdown handler, so a
      // runner that dies without it leaves the row at PROCESSING forever;
      // the dispatcher's reaper needs the PID to tell such an orphan from a
      // genuinely running task. Guarded: the column arrives with update
      // 7303, and this code can run against a not-yet-updated schema.
      if (db_field_exists('hosting_task', 'pid')) {
        db_update('hosting_task')
          ->fields(array('pid' => (int) getmypid()))
          ->condition('vid', $task->vid)
          ->execute();
      }

      // Set the Drush contexts.
      drush_set_context('HOSTING_TASK', $task);
      drush_set_context('DRUSH_LOG_CALLBACK', '_hosting_task_log');
      drush_log(dt("Task starts processing") . ': ' . $task->title, 'queue');
      // The stale holder's notice above went to watchdog and to output that
      // a forked runner throws away: say it here too, in the task's own log,
      // at a level that does not downgrade the task.
      if ($got === 'stale' && is_array($stale)) {
        drush_log(dt('This task runs beside a task runner that has held this instance past the ceiling (task node/@nid, pid @pid, server connection @conn, since @since). Kill that runner if it is hung; drush @hostmaster hosting-runner-lock --release frees its connection.', array(
          '@nid' => (int) $stale['nid'],
          '@pid' => (int) $stale['pid'],
          '@conn' => (int) $stale['conn'],
          '@since' => format_date((int) $stale['since'], 'short'),
        )), 'advisory');
      }

      if (!empty($task->task_args['backup_mode'])) {

        // Extract the backup_mode from the task arguments if available.
        if (isset($id)) {
          drush_log(dt("Extracting the backup_mode from the task arguments if available") . ': ' . $id, 'queue');
        }
        if (isset($is_numeric)) {
          drush_log(dt("Task is_numeric node to load was ") . ': ' . $is_numeric, 'queue');
        }
        if (isset($is_string)) {
          drush_log(dt("Task is_string and type was ") . ': ' . $is_string, 'queue');
        }
        if (isset($ref_nid)) {
          drush_log(dt("Task ref-nid was ") . ': ' . $ref_nid, 'queue');
        }
        if (isset($type) && isset($name) && isset($task_args[$name])) {
          drush_log(dt("Task add values were ") . ':: ' . $ref->nid . ' :: ' . $type . ' :: ' . $task_args[$name], 'queue');
        }
        if (isset($selected_backup_mode)) {
          drush_log(dt("Uses drush_set_option to set selected_backup_mode to") . ': ' . $selected_backup_mode, 'queue');
        }
        if (defined('AEGIR_BACKUP_MODE_CTRL')) {
          drush_log(dt("AEGIR_BACKUP_MODE_CTRL was ") . ': ' . AEGIR_BACKUP_MODE_CTRL, 'queue');
        }

        drush_set_option('selected_backup_mode', $selected_backup_mode);

        // Verify if the operation was successful.
        if ($bytes_written === FALSE) {
          drush_log(dt("Failed to write the backup mode to the control file"), 'queue');
        }
        else {
          drush_log(dt("Backup mode successfully written to the control file"), 'queue');
        }
      }
      else {
        // Only non-backup task types reach this branch now; a backup task
        // always carries a mode (explicit or the default applied above).
        drush_log(dt("No backup mode involved for this task type"), 'debug');
      }

      // Load Task Info.
      $tasks_info = hosting_available_tasks($task->ref->type);

      // Find task type and pass through if it needs provision_save.
      if (isset($tasks_info[$task->task_type])) {
        $task->task_info = $tasks_info[$task->task_type];
      }
    }
    else {
      drush_set_error('HOSTING_INVALID_TASK', t("Could not find or create a '!type' task for hosting context '!context'.", array(
        '!type' => $type,
        '!context' => $id,
      )));
    }
  }
  else {
    drush_set_error('HOSTING_TASK_LOAD_FAILED', t("Failed to load or create a task for ID '!id'.", array('!id' => $id)));
  }
}

/**
 * Drush hosting task command.
 *
 * This is the main way that the frontend communicates with the backend. Tasks
 * correspond to backend drush commands, and the results and log of the command
 * are attached to the task for reference.
 *
 * @see drush_hosting_task_validate()
 * @see hook_hosting_TASK_OBJECT_context_options()
 */
function drush_hosting_task() {
  $task = &drush_get_context('HOSTING_TASK');
  $output = array();
  $mode = drush_get_option('debug', FALSE) ? 'GET' : 'POST';

  // Make sure argument order is correct.
  ksort($task->args);

  // If this task type needs it, run provision-save to create the named context.
  if (!empty($task->task_info['provision_save'])) {
    // Invoke hook_hosting_TASK_OBJECT_context_options()
    // We copy module_invoke_all() here because it doesn't pass by
    // reference and it breaks under PHP 5.3
    $hook = 'hosting_' . $task->ref->type . '_context_options';
    foreach (module_implements($hook) as $module) {
      $function = $module . '_' . $hook;
      call_user_func_array($function, array(&$task));
    }

    drush_invoke_process('@none', 'provision-save', array('@' . $task->ref->hosting_name), $task->context_options, array('method' => $mode, 'integrate' => TRUE));
  }

  if (($task->ref->type == 'site' && $task->ref->site_status == HOSTING_SITE_DELETED)
    || ($task->ref->type == 'platform' && $task->ref->platform_status == HOSTING_PLATFORM_DELETED)) {

    // We're performing a task on a site that has been deleted...
    // d() will not be returning a site object.
    $alias = '@none';
  }
  else {
    $alias = $task->ref->hosting_name;
  }

  if (!isset($task->task_command)) {
    // A task created in this very process by the string+type form
    // (hosting_add_task() in the validate hook) never went through
    // hosting_task_load(), which is where the command a module declared for
    // the type is attached. Read the same registry here, so a task type whose
    // backend command is not provision-<type> resolves when it is chained by
    // type name; the derived form stays the fallback for undeclared types.
    $types = hosting_available_tasks($task->ref->type);
    if (isset($types[$task->task_type]['command']) && $types[$task->task_type]['command'] !== '') {
      $task->task_command = $types[$task->task_type]['command'];
    }
    else {
      $task->task_command = 'provision-' . $task->task_type;
    }
  }
  // Run the actual command. Adding alias here to work around Drush API.
  $output = provision_backend_invoke($alias, $task->task_command, $task->args, $task->options, $mode);
  // Drush returns FALSE, and sets no error, when the command printed nothing:
  // it never ran (a launcher that knows no such command exits quietly).
  // Every task command reports back, even when it fails.
  if ($output === FALSE && !drush_get_error() && !drush_get_context('DRUSH_SIMULATE')) {
    drush_set_error('HOSTING_TASK_NO_OUTPUT', dt('The @command command for @alias returned nothing: it did not run.', array('@command' => $task->task_command, '@alias' => $alias)));
  }
  // Pass the drush output back to the HOOK_post_hosting_TASK_task() and
  // HOOK_hosting_TASK_task_rollback() hooks, as the $data argument.
  drush_set_context('HOSTING_DRUSH_OUTPUT', $output);

  // The backup mode ctrl file is a one-shot channel consumed by the backend
  // invoke above; removing it here keeps a later task's implicit backups from
  // inheriting this task's mode.
  if (!empty($task->task_args['backup_mode']) && is_file(AEGIR_BACKUP_MODE_CTRL)) {
    @unlink(AEGIR_BACKUP_MODE_CTRL);
    if (is_file(AEGIR_BACKUP_MODE_CTRL)) {
      drush_log(dt("Could not remove the backup mode control file @path after the task - implicit backups may inherit its mode.", array('@path' => AEGIR_BACKUP_MODE_CTRL)), 'warning');
    }
  }

  // On succesful delete, remove the named context.
  if ($task->task_type === 'delete' && !drush_get_error()) {
    drush_invoke_process('@none', 'provision-save', array('@' . $task->ref->hosting_name), array('delete' => TRUE), array('method' => $mode, 'integrate' => TRUE));
  }

  // New revision is created at the beginning of function.
  $task->revision = FALSE;
  $task->delta = microtime(TRUE) - $task->executed;
  node_save($task);
}

/**
 * Rollback hook for the hosting-task Drush command.
 *
 * @see hook_hosting_TASK_TYPE_task_rollback()
 */
function drush_hosting_task_rollback() {
  $task = &drush_get_context('HOSTING_TASK');
  $hook = sprintf("hosting_%s_task_rollback", str_replace('-', '_', $task->task_type));
  drush_log(dt('Invoking :hook hooks.', array(':hook' => $hook)));
  module_invoke_all($hook, $task, drush_get_context('HOSTING_DRUSH_OUTPUT'));
}

/**
 * Post completion hook for the hosting-task Drush command.
 *
 * @see hook_post_hosting_TASK_TYPE_task()
 */
function drush_hosting_post_hosting_task($task) {
  $task = &drush_get_context('HOSTING_TASK');

  $hook = sprintf("post_hosting_%s_task", str_replace('-', '_', $task->task_type));
  drush_log(dt('Invoking :hook hooks.', array(':hook' => $hook)));
  module_invoke_all($hook, $task, drush_get_context('HOSTING_DRUSH_OUTPUT'));
}
